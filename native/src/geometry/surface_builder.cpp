#include "geometry/surface_builder.hpp"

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
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace frame::surface_builder {

namespace {

constexpr f64 kPi = 3.1415926535897932384626433832795;
constexpr f64 kTwoPi = 6.283185307179586476925286766559;
constexpr f64 kEps = std::numeric_limits<f64>::epsilon();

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

void bezPieceInto(const std::array<Vec3d, 4>& c, f64 t, f64 out[3]) {
    const f64 u = 1.0 - t;
    const f64 u2 = u * u;
    const f64 t2 = t * t;
    const f64 b0 = u2 * u;
    const f64 b1 = 3.0 * u2 * t;
    const f64 b2 = 3.0 * u * t2;
    const f64 b3 = t2 * t;
    out[0] = b0 * c[0].x + b1 * c[1].x + b2 * c[2].x + b3 * c[3].x;
    out[1] = b0 * c[0].y + b1 * c[1].y + b2 * c[2].y + b3 * c[3].y;
    out[2] = b0 * c[0].z + b1 * c[1].z + b2 * c[2].z + b3 * c[3].z;
}

void bezInto(const CubicEdge& c, f64 t, f64 out[3]) {
    if (!c.pieces.empty() && c.knots.size() == c.pieces.size() + 1u) {
        const auto& k = c.knots;
        size_t lo = 0;
        size_t hi = k.size() - 1;
        t = c01(t);
        while (hi - lo > 1) {
            const size_t m = (lo + hi) >> 1;
            if (k[m] <= t) lo = m;
            else hi = m;
        }
        const f64 dt = k[lo + 1] - k[lo];
        bezPieceInto(c.pieces[lo], (t - k[lo]) / (dt != 0.0 ? dt : 1.0), out);
        return;
    }
    bezPieceInto(c.cp, t, out);
}

void derivPieceInto(const std::array<Vec3d, 4>& c, f64 t, f64 out[3]) {
    const f64 u = 1.0 - t;
    const f64 b0 = 3.0 * u * u;
    const f64 b1 = 6.0 * u * t;
    const f64 b2 = 3.0 * t * t;
    out[0] = b0 * (c[1].x - c[0].x) + b1 * (c[2].x - c[1].x) + b2 * (c[3].x - c[2].x);
    out[1] = b0 * (c[1].y - c[0].y) + b1 * (c[2].y - c[1].y) + b2 * (c[3].y - c[2].y);
    out[2] = b0 * (c[1].z - c[0].z) + b1 * (c[2].z - c[1].z) + b2 * (c[3].z - c[2].z);
}

void derivInto(const CubicEdge& c, f64 t, f64 out[3]) {
    if (!c.pieces.empty() && c.knots.size() == c.pieces.size() + 1u) {
        const auto& k = c.knots;
        size_t lo = 0;
        size_t hi = k.size() - 1;
        t = c01(t);
        while (hi - lo > 1) {
            const size_t m = (lo + hi) >> 1;
            if (k[m] <= t) lo = m;
            else hi = m;
        }
        const f64 dt = k[lo + 1] - k[lo];
        const f64 inv = 1.0 / (dt != 0.0 ? dt : 1.0);
        derivPieceInto(c.pieces[lo], (t - k[lo]) * inv, out);
        out[0] *= inv;
        out[1] *= inv;
        out[2] *= inv;
        return;
    }
    derivPieceInto(c.cp, t, out);
}

void tangentPieceInto(const std::array<Vec3d, 4>& c, f64 t, f64 out[3]) {
    derivPieceInto(c, t, out);
    if (out[0] * out[0] + out[1] * out[1] + out[2] * out[2] > 1e-24) return;
    if (t <= 1e-12) {
        for (int i = 1; i < 4; ++i) {
            const f64 dx = c[i].x - c[0].x;
            const f64 dy = c[i].y - c[0].y;
            const f64 dz = c[i].z - c[0].z;
            if (dx * dx + dy * dy + dz * dz > 1e-24) {
                out[0] = dx; out[1] = dy; out[2] = dz;
                return;
            }
        }
    } else if (t >= 1.0 - 1e-12) {
        for (int i = 2; i >= 0; --i) {
            const f64 dx = c[3].x - c[i].x;
            const f64 dy = c[3].y - c[i].y;
            const f64 dz = c[3].z - c[i].z;
            if (dx * dx + dy * dy + dz * dz > 1e-24) {
                out[0] = dx; out[1] = dy; out[2] = dz;
                return;
            }
        }
    } else {
        const f64 u = 1.0 - t;
        const f64 dx = 6.0 * (u * (c[2].x - 2.0 * c[1].x + c[0].x) + t * (c[3].x - 2.0 * c[2].x + c[1].x));
        const f64 dy = 6.0 * (u * (c[2].y - 2.0 * c[1].y + c[0].y) + t * (c[3].y - 2.0 * c[2].y + c[1].y));
        const f64 dz = 6.0 * (u * (c[2].z - 2.0 * c[1].z + c[0].z) + t * (c[3].z - 2.0 * c[2].z + c[1].z));
        if (dx * dx + dy * dy + dz * dz > 1e-24) {
            out[0] = dx; out[1] = dy; out[2] = dz;
            return;
        }
    }
    out[0] = c[3].x - c[0].x;
    out[1] = c[3].y - c[0].y;
    out[2] = c[3].z - c[0].z;
}

void tangentInto(const CubicEdge& c, f64 t, f64 out[3]) {
    derivInto(c, t, out);
    if (out[0] * out[0] + out[1] * out[1] + out[2] * out[2] > 1e-24) return;
    if (!c.pieces.empty() && c.knots.size() == c.pieces.size() + 1u) {
        const auto& k = c.knots;
        size_t lo = 0;
        size_t hi = k.size() - 1;
        t = c01(t);
        while (hi - lo > 1) {
            const size_t m = (lo + hi) >> 1;
            if (k[m] <= t) lo = m;
            else hi = m;
        }
        const f64 dt = k[lo + 1] - k[lo];
        tangentPieceInto(c.pieces[lo], (t - k[lo]) / (dt != 0.0 ? dt : 1.0), out);
        return;
    }
    tangentPieceInto(c.cp, t, out);
}

std::array<Vec3d, 4> normalizePiece(const std::array<Vec3d, 4>& c) {
    const f64 h0 = vlen(vsub(c[1], c[0]));
    const f64 h1 = vlen(vsub(c[3], c[2]));
    const f64 ch = vlen(vsub(c[3], c[0]));
    if (ch > 1e-12 && h0 <= 1e-12 * ch && h1 <= 1e-12 * ch) {
        return {c[0], vmix(c[0], c[3], 1.0 / 3.0), vmix(c[0], c[3], 2.0 / 3.0), c[3]};
    }
    return c;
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
    const CubicEdge c = out.flipped ? reverseCubicEdge(rawCurve) : rawCurve;

    std::vector<f64> pts(3 * (N + 1));
    std::vector<f64> T(3 * (N + 1));
    out.R.assign(3 * (N + 1), 0.0);
    out.cum.assign(N + 1, 0.0);

    for (u32 i = 0; i <= N; ++i) {
        const f64 u = static_cast<f64>(i) / static_cast<f64>(N);
        const size_t o = 3u * i;
        bezInto(c, u, pts.data() + o);
        tangentInto(c, u, T.data() + o);
        const f64 tl = std::sqrt(T[o] * T[o] + T[o + 1] * T[o + 1] + T[o + 2] * T[o + 2]);
        if (tl > 1e-30) {
            const f64 inv = 1.0 / tl;
            T[o] *= inv; T[o + 1] *= inv; T[o + 2] *= inv;
        } else {
            T[o] = T[o + 1] = T[o + 2] = 0.0;
        }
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
    auto edgeKey = [](u32 u, u32 v) -> u64 {
        return u < v ? (static_cast<u64>(u) << 32) | v : (static_cast<u64>(v) << 32) | u;
    };
    std::unordered_map<u64, i32> edgeToHalf;
    edgeToHalf.reserve(numH);
    std::vector<i32> opp(numH, -1);
    for (size_t h = 0; h < numH; ++h) {
        const size_t tr = h / 3u;
        const size_t k = h % 3u;
        const u32 u = indices[h];
        const u32 v = indices[tr * 3u + (k + 1u) % 3u];
        const u64 ek = edgeKey(u, v);
        auto it = edgeToHalf.find(ek);
        if (it == edgeToHalf.end()) {
            edgeToHalf.emplace(ek, static_cast<i32>(h));
        } else {
            opp[h] = it->second;
            opp[static_cast<size_t>(it->second)] = static_cast<i32>(h);
        }
    }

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
    auto nbDot = [&](i32 oh, f64 nx, f64 ny, f64 nz) -> f64 {
        if (oh < 0) return 1.0;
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
            const i32 oh = opp[h];
            if (oh < static_cast<i32>(h)) continue;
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
            const i32 o01 = opp[h01], o02 = opp[h02], o11 = opp[h11], o12 = opp[h12];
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
            opp[t0 * 3u] = o11; if (o11 >= 0) opp[static_cast<size_t>(o11)] = static_cast<i32>(t0 * 3u);
            opp[t0 * 3u + 1u] = static_cast<i32>(t1 * 3u + 2u);
            opp[t1 * 3u + 2u] = static_cast<i32>(t0 * 3u + 1u);
            opp[t0 * 3u + 2u] = o02; if (o02 >= 0) opp[static_cast<size_t>(o02)] = static_cast<i32>(t0 * 3u + 2u);
            opp[t1 * 3u] = o12; if (o12 >= 0) opp[static_cast<size_t>(o12)] = static_cast<i32>(t1 * 3u);
            opp[t1 * 3u + 1u] = o01; if (o01 >= 0) opp[static_cast<size_t>(o01)] = static_cast<i32>(t1 * 3u + 1u);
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
        if (!e.pieces.empty()) {
            for (const auto& pc : e.pieces) {
                for (const auto& pt : pc) if (!checkPt(pt)) return false;
            }
        } else {
            for (const auto& pt : e.cp) if (!checkPt(pt)) return false;
        }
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

bool earClipFlat(const std::vector<f64>& bUv, std::vector<u32>& outIndices, std::string* outError) {
    const size_t n = bUv.size() / 2u;
    std::vector<u32> a(n);
    for (size_t i = 0; i < n; ++i) a[i] = static_cast<u32>(i);
    auto cr = [&](u32 i, u32 j, u32 k) -> f64 {
        return (bUv[2 * j] - bUv[2 * i]) * (bUv[2 * k + 1] - bUv[2 * i + 1]) -
               (bUv[2 * j + 1] - bUv[2 * i + 1]) * (bUv[2 * k] - bUv[2 * i]);
    };
    outIndices.clear();
    outIndices.reserve((n > 2 ? n - 2 : 0) * 3u);
    while (a.size() > 3) {
        bool clipped = false;
        for (size_t i = 0; i < a.size(); ++i) {
            const u32 p = a[(i + a.size() - 1) % a.size()];
            const u32 c = a[i];
            const u32 nx = a[(i + 1) % a.size()];
            if (!(cr(p, c, nx) > 1e-20)) continue;
            bool blocked = false;
            for (u32 q : a) {
                if (q != p && q != c && q != nx &&
                    cr(p, c, q) >= -1e-18 && cr(c, nx, q) >= -1e-18 && cr(nx, p, q) >= -1e-18) {
                    blocked = true;
                    break;
                }
            }
            if (!blocked) {
                outIndices.push_back(p);
                outIndices.push_back(c);
                outIndices.push_back(nx);
                a.erase(a.begin() + static_cast<ptrdiff_t>(i));
                clipped = true;
                break;
            }
        }
        if (!clipped) {
            if (outError) *outError = "SurfaceBuilder: flat perimeter could not be triangulated without losing samples";
            return false;
        }
    }
    if (a.size() == 3) {
        outIndices.push_back(a[0]);
        outIndices.push_back(a[1]);
        outIndices.push_back(a[2]);
    }
    return true;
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

Vec3d cellSampleTangent(const std::array<Vec3d, 4>& cp, f64 t) {
    Vec3d d = spline_sampling::cubicDerivative(cp.data(), t);
    if (vlen(d) > 1e-10) {
        const f64 l = vlen(d);
        return l > 1e-12 ? vmul(d, 1.0 / l) : Vec3d{0.0, 0.0, 0.0};
    }
    const f64 step = t < 0.5 ? 1e-4 : -1e-4;
    d = vsub(spline_sampling::cubicPoint(cp.data(), clampD(t + step, 0.0, 1.0)),
             spline_sampling::cubicPoint(cp.data(), clampD(t - step, 0.0, 1.0)));
    const f64 l = vlen(d);
    return l > 1e-12 ? vmul(d, 1.0 / l) : Vec3d{0.0, 0.0, 0.0};
}

Vec3d patchUnit(const Vec3d& a) {
    const f64 l = vlen(a);
    return (l > 0.0 && std::isfinite(l)) ? vmul(a, 1.0 / l) : Vec3d{0.0, 0.0, 0.0};
}

Vec3d patchPlane(const std::vector<Vec3d>& points) {
    if (points.empty()) return {0.0, 0.0, 0.0};
    const Vec3d origin = points[0];
    Vec3d axis{0.0, 0.0, 0.0};
    f64 axisLen = 0.0;
    for (const auto& p : points) {
        const Vec3d v = vsub(p, origin);
        const f64 l = vlen(v);
        if (l > axisLen) { axis = v; axisLen = l; }
    }
    axis = patchUnit(axis);
    Vec3d normal{0.0, 0.0, 0.0};
    f64 normLen = 0.0;
    for (const auto& p : points) {
        const Vec3d n = vcross(axis, vsub(p, origin));
        const f64 l = vlen(n);
        if (l > normLen) { normal = n; normLen = l; }
    }
    return patchUnit(normal);
}

bool isOuterLoopFolded(const std::vector<Vec3d>& pts) {
    const size_t m = pts.size();
    if (m < 4) return false;
    const Vec3d n0 = pts[0];
    Vec3d r{0.0, 0.0, 0.0};
    f64 rLen = 0.0;
    for (size_t i = 1; i + 1 < m; ++i) {
        const Vec3d s = vcross(vsub(pts[i], n0), vsub(pts[i + 1], n0));
        const f64 sl = vlen(s);
        if (sl > rLen) { r = s; rLen = sl; }
    }
    int axis = 0;
    for (int i = 1; i < 3; ++i) {
        if (std::abs(vcomp(r, i)) > std::abs(vcomp(r, axis))) axis = i;
    }
    const int a = (axis + 1) % 3;
    const int b = (axis + 2) % 3;
    f64 u = 1e-30;
    for (const auto& p : pts) u = std::max(u, vlen(vsub(p, n0)));
    std::vector<Vec2d> f(m);
    for (size_t i = 0; i < m; ++i) {
        f[i] = {(vcomp(pts[i], a) - vcomp(n0, a)) / u, (vcomp(pts[i], b) - vcomp(n0, b)) / u};
    }
    auto cross2 = [](const Vec2d& p, const Vec2d& q, const Vec2d& s) {
        return (q.x - p.x) * (s.y - p.y) - (q.y - p.y) * (s.x - p.x);
    };
    constexpr f64 h = 1e-10;
    for (size_t e = 0; e < m; ++e) {
        for (size_t t = e + 2; t < m; ++t) {
            if (e == 0 && t == m - 1) continue;
            const auto& p0 = f[e];
            const auto& p1 = f[(e + 1) % m];
            const auto& q0 = f[t];
            const auto& q1 = f[(t + 1) % m];
            if (std::max(p0.x, p1.x) + h < std::min(q0.x, q1.x) ||
                std::max(q0.x, q1.x) + h < std::min(p0.x, p1.x) ||
                std::max(p0.y, p1.y) + h < std::min(q0.y, q1.y) ||
                std::max(q0.y, q1.y) + h < std::min(p0.y, p1.y)) {
                continue;
            }
            const f64 c1 = cross2(p0, p1, q0);
            const f64 c2 = cross2(p0, p1, q1);
            const f64 c3 = cross2(q0, q1, p0);
            const f64 c4 = cross2(q0, q1, p1);
            if (((c1 > h && c2 < -h) || (c1 < -h && c2 > h)) &&
                ((c3 > h && c4 < -h) || (c3 < -h && c4 > h))) {
                return true;
            }
        }
    }
    return false;
}

template <typename CoordT>
bool orientSurfaceImpl(const CoordT* positions,
                       u32 vertCount,
                       u32* indices,
                       u32 triCount,
                       bool closed,
                       OrientSurfaceReport& outReport,
                       u8* outFlips,
                       const i32* faceGroups,
                       std::string* outError) {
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
        i32 source = 0;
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
            c.source = faceGroups ? faceGroups[n] : 0;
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
                if (cj != ci && comps[cj].source == comp.source && pointInsideComp(comps[cj], pt)) {
                    ++depth;
                }
            }
        }
        const int wantSign = (depth & 1u) ? -1 : 1;
        const int volSign = comp.volume > 0.0 ? 1 : (comp.volume < 0.0 ? -1 : 0);
        if (closed && volSign != wantSign) {
            for (u32 f : comp.faces) {
                std::swap(indices[3u * f + 1u], indices[3u * f + 2u]);
                if (outFlips) outFlips[f] = 1u;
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
    f64 out[3];
    bezInto(c, t, out);
    return {out[0], out[1], out[2]};
}

Vec3d cubicEdgeDeriv(const CubicEdge& c, f64 t) {
    f64 out[3];
    derivInto(c, t, out);
    return {out[0], out[1], out[2]};
}

Vec3d cubicEdgeTangent(const CubicEdge& c, f64 t) {
    f64 out[3];
    tangentInto(c, t, out);
    return {out[0], out[1], out[2]};
}

CubicEdge normalizeCubicEdge(const CubicEdge& c) {
    CubicEdge r;
    if (!c.pieces.empty()) {
        r.cp = c.cp;
        r.knots = c.knots;
        r.pieces.reserve(c.pieces.size());
        for (const auto& pc : c.pieces) r.pieces.push_back(normalizePiece(pc));
        return r;
    }
    r.cp = normalizePiece(c.cp);
    return r;
}

CubicEdge reverseCubicEdge(const CubicEdge& c) {
    CubicEdge r;
    r.cp = {c.cp[3], c.cp[2], c.cp[1], c.cp[0]};
    if (!c.pieces.empty()) {
        r.pieces.reserve(c.pieces.size());
        for (size_t i = c.pieces.size(); i > 0; --i) {
            const auto& pc = c.pieces[i - 1];
            r.pieces.push_back({pc[3], pc[2], pc[1], pc[0]});
        }
        r.knots.reserve(c.knots.size());
        for (size_t i = c.knots.size(); i > 0; --i) {
            r.knots.push_back(1.0 - c.knots[i - 1]);
        }
    }
    return r;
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

    tangentInto(rawCurve, t, out);
    f64 tx = out[0], ty = out[1], tz = out[2];
    const f64 tl = std::sqrt(tx * tx + ty * ty + tz * tz);
    if (tl > 1e-30) {
        const f64 inv = 1.0 / tl;
        tx *= inv; ty *= inv; tz *= inv;
        out[0] = tx; out[1] = ty; out[2] = tz;
    } else {
        tx = ty = tz = out[0] = out[1] = out[2] = 0.0;
    }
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
    if (!hasArcMaps || k >= arcMaps.size() || arcMaps[k].empty()) return c01(u);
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
    if (n < 2u || n > 5u) {
        if (outError) *outError = "Supported side count: 2, 3, 4 or 5";
        return false;
    }
    out.n = n;
    out.interactive = options.interactive;
    out.fastPatch = options.fastPatch;
    out.rawEdges = rawIn;

    for (u32 i = 0; i < n; ++i) {
        const auto& e = out.rawEdges[i];
        for (int k = 0; k < 4; ++k) {
            if (!isFinitePt(e.cp[k])) {
                if (outError) *outError = "Four finite 3D control points required";
                return false;
            }
        }
        if (vlen(vsub(e.cp[3], out.rawEdges[(i + 1u) % n].cp[0])) > 1e-8) {
            if (outError) *outError = "Open boundary";
            return false;
        }
        if (vlen(vsub(e.cp[3], e.cp[0])) < 1e-9) {
            if (outError) *outError = "Degenerate edge";
            return false;
        }
        if (!e.pieces.empty()) {
            if (e.knots.size() != e.pieces.size() + 1u) {
                if (outError) *outError = "Invalid piecewise cubic edge knots or control points";
                return false;
            }
            for (size_t j = 0; j < e.knots.size(); ++j) {
                if (!std::isfinite(e.knots[j]) || (j > 0u && e.knots[j] < e.knots[j - 1u])) {
                    if (outError) *outError = "Invalid piecewise cubic edge knots or control points";
                    return false;
                }
            }
            if (!(e.knots.back() > e.knots.front())) {
                if (outError) *outError = "Invalid piecewise cubic edge knots or control points";
                return false;
            }
            for (const auto& piece : e.pieces) {
                for (int k = 0; k < 4; ++k) {
                    if (!isFinitePt(piece[k])) {
                        if (outError) *outError = "Invalid piecewise cubic edge knots or control points";
                        return false;
                    }
                }
            }
        }
    }

    out.domain.resize(n);
    for (u32 i = 0; i < n; ++i) {
        const f64 ang = -kPi / 2.0 + kTwoPi * static_cast<f64>(i) / static_cast<f64>(n);
        out.domain[i] = {std::cos(ang), std::sin(ang)};
    }

    bool anyPieces = false;
    for (const auto& e : out.rawEdges) {
        if (!e.pieces.empty()) { anyPieces = true; break; }
    }

    if (n == 4u && !anyPieces) {
        bool trans = true;
        for (u32 i = 0; i < 2u && trans; ++i) {
            const auto& a = out.rawEdges[i].cp;
            const auto& b = out.rawEdges[i + 2u].cp;
            const Vec3d d = vsub(b[3], a[0]);
            const f64 sc = std::max({vlen(d), vlen(vsub(a[3], a[0])), 1e-30});
            for (int k = 0; k < 4; ++k) {
                if (vlen(vsub(vsub(b[3 - k], a[k]), d)) > 1e-12 * sc) {
                    trans = false;
                    break;
                }
            }
        }
        out.quadTranslation = trans;
    }

    if (n == 4u && !out.quadTranslation && !anyPieces) {
        auto lineW = [](const std::array<Vec3d, 4>& e, std::array<f64, 4>& w) -> bool {
            const Vec3d d = vsub(e[3], e[0]);
            const f64 l2 = vdot(d, d);
            if (!(l2 > 1e-24)) return false;
            for (int k = 0; k < 4; ++k) w[k] = vdot(vsub(e[k], e[0]), d) / l2;
            if (w[1] < -1e-12 || w[2] > 1.0 + 1e-12 || w[2] < w[1]) return false;
            const f64 tol = 1e-10 * std::sqrt(l2);
            for (int k = 0; k < 4; ++k) {
                if (vlen(vsub(vsub(e[k], e[0]), vmul(d, w[k]))) > tol) return false;
            }
            return true;
        };
        for (u32 base = 0; base < 2u; ++base) {
            std::array<f64, 4> aW{}, bW{};
            const auto& eA = out.rawEdges[(base + 1u) % 4u].cp;
            const auto& eBRaw = out.rawEdges[(base + 3u) % 4u].cp;
            const std::array<Vec3d, 4> eB{eBRaw[3], eBRaw[2], eBRaw[1], eBRaw[0]};
            if (lineW(eA, aW) && lineW(eB, bW)) {
                bool match = true;
                for (int k = 0; k < 4; ++k) {
                    if (std::abs(aW[k] - bW[k]) >= 1e-10) { match = false; break; }
                }
                if (match) {
                    out.hasQuadRuled = true;
                    out.quadRuledBase = base;
                    out.quadRuledW = aW;
                    break;
                }
            }
        }
    }

    if (out.quadTranslation || out.hasQuadRuled) {
        out.edges = out.rawEdges;
    } else {
        out.edges.reserve(n);
        for (const auto& e : out.rawEdges) out.edges.push_back(normalizeCubicEdge(e));
    }

    if (!options.arcMaps.empty()) {
        out.hasArcMaps = true;
        out.arcMaps = options.arcMaps;
    }

    Vec3d center{0.0, 0.0, 0.0};
    for (u32 i = 0; i < n; ++i) center = vadd(center, out.edges[i].cp[0]);
    center = vmul(center, 1.0 / static_cast<f64>(n));

    const u32 rmfN = options.fastPatch ? fast_patch::kFastRmfSteps : options.interactive ? 32u : 64u;
    if (!out.quadTranslation && !out.hasQuadRuled) {
        out.sides.resize(n);
        for (u32 k = 0; k < n; ++k) {
            const auto& prev = out.edges[(k + n - 1u) % n];
            const auto& next = out.edges[(k + 1u) % n];
            const Vec3d d0Vec = vmul(cubicEdgeDeriv(prev, 1.0), -1.0);
            const Vec3d d1Vec = cubicEdgeDeriv(next, 0.0);
            const f64 pCh = vlen(vsub(prev.cp[3], prev.cp[0]));
            const f64 nCh = vlen(vsub(next.cp[3], next.cp[0]));
            const bool d0HasLen = vlen(d0Vec) > 1e-12 * pCh;
            const bool d1HasLen = vlen(d1Vec) > 1e-12 * nCh;
            const Vec3d d0Dir = d0HasLen ? vunit(d0Vec) : vunit(vmul(cubicEdgeTangent(prev, 1.0), -1.0));
            const Vec3d d1Dir = d1HasLen ? vunit(d1Vec) : vunit(cubicEdgeTangent(next, 0.0));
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
                const f64 c = vdot(vunit(vmul(cubicEdgeTangent(prev, 1.0), -1.0)),
                                   vunit(cubicEdgeTangent(next, 0.0)));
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
                const Vec3d arr0Vec = vmul(cubicEdgeDeriv(ePrev, 0.0), -1.0);
                const Vec3d arr1Vec = cubicEdgeDeriv(eNext, 1.0);
                const bool a0Has = vlen(arr0Vec) > 1e-12 * vlen(vsub(ePrev.cp[3], ePrev.cp[0]));
                const bool a1Has = vlen(arr1Vec) > 1e-12 * vlen(vsub(eNext.cp[3], eNext.cp[0]));
                const Vec3d arr0Dir = a0Has ? vunit(arr0Vec) : vunit(vmul(cubicEdgeTangent(ePrev, 0.0), -1.0));
                const Vec3d arr1Dir = a1Has ? vunit(arr1Vec) : vunit(cubicEdgeTangent(eNext, 1.0));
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
            const f64 scaleL = 1.0 / (2.0 * std::sin(kPi / 5.0) * std::cos(kPi / 5.0));
            for (u32 i = 0; i < 5u; ++i) {
                const auto& A = out.domain[i];
                const auto& B = out.domain[(i + 1u) % 5u];
                out.pentLines[i] = {(A.y - B.y) * scaleL, (B.x - A.x) * scaleL, (A.x * B.y - B.x * A.y) * scaleL};
            }
            std::array<Vec3d, 5> vertexNormals{};
            for (u32 j = 0; j < 5u; ++j) {
                vertexNormals[j] = vunit(vcross(
                    vunit(cubicEdgeTangent(out.edges[j], 0.0)),
                    vunit(vmul(cubicEdgeTangent(out.edges[(j + 4u) % 5u], 1.0), -1.0))));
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
                const Vec3d arr0Vec = vmul(cubicEdgeDeriv(ePrev, 0.0), -1.0);
                const Vec3d arr1Vec = cubicEdgeDeriv(eNext, 1.0);
                const bool a0Has = vlen(arr0Vec) > 1e-12 * vlen(vsub(ePrev.cp[3], ePrev.cp[0]));
                const bool a1Has = vlen(arr1Vec) > 1e-12 * vlen(vsub(eNext.cp[3], eNext.cp[0]));
                const Vec3d D0 = a0Has ? vunit(arr0Vec) : vunit(vmul(cubicEdgeTangent(ePrev, 0.0), -1.0));
                const Vec3d D4 = a1Has ? vunit(arr1Vec) : vunit(cubicEdgeTangent(eNext, 1.0));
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

void SurfacePatch::differential(f64 u, f64 v, Vec3d& outP, Vec3d& outDu, Vec3d& outDv) const {
    constexpr f64 h = 1e-6;
    outP = evaluate(u, v);
    const f64 u0 = (n == 4u || n == 2u) ? std::max(0.0, u - h) : (u - h);
    const f64 u1 = (n == 4u || n == 2u) ? std::min(1.0, u + h) : (u + h);
    const f64 v0 = (n == 4u || n == 2u) ? std::max(0.0, v - h) : (v - h);
    const f64 v1 = (n == 4u || n == 2u) ? std::min(1.0, v + h) : (v + h);
    const f64 duDen = (u1 - u0) != 0.0 ? (u1 - u0) : 1.0;
    const f64 dvDen = (v1 - v0) != 0.0 ? (v1 - v0) : 1.0;
    outDu = vmul(vsub(evaluate(u1, v), evaluate(u0, v)), 1.0 / duDen);
    outDv = vmul(vsub(evaluate(u, v1), evaluate(u, v0)), 1.0 / dvDen);
}

void SurfacePatch::boundaryTransverseInto(u32 k, f64 nativeT, f64 out[3]) const {
    if (!quadTranslation && !hasQuadRuled) {
        f64 bt[10];
        sides[k].crossField.evalDirInto(nativeT, bt);
        out[0] = bt[3]; out[1] = bt[4]; out[2] = bt[5];
        return;
    }
    const Vec3d v = boundaryTransverse(k, nativeT);
    out[0] = v.x; out[1] = v.y; out[2] = v.z;
}

Vec3d SurfacePatch::boundaryTransverse(u32 k, f64 nativeT) const {
    if (quadTranslation) {
        const Vec3d tv = vunit(cubicEdgeTangent(edges[k], nativeT));
        const Vec3d oth = vunit((k % 2u == 0u)
            ? cubicEdgeTangent(edges[1], k == 0u ? 0.0 : 1.0)
            : cubicEdgeTangent(edges[0], k == 1u ? 1.0 : 0.0));
        const Vec3d cr = vcross(tv, oth);
        return vlen(cr) > 256.0 * kEps ? vunit(vcross(vunit(cr), tv)) : Vec3d{0.0, 0.0, 0.0};
    }
    if (hasQuadRuled) {
        const u32 base = quadRuledBase;
        const u32 o = (k + 4u - base) % 4u;
        const Vec3d tv = vunit(cubicEdgeTangent(edges[k], nativeT));
        Vec3d d{};
        if (o % 2u == 0u) {
            const f64 s = (o == 0u) ? nativeT : (1.0 - nativeT);
            d = vsub(cubicEdgePoint(edges[base + 2u], 1.0 - s), cubicEdgePoint(edges[base], s));
        } else {
            const f64 l = (o == 1u) ? 1.0 : 0.0;
            const f64 y = (o == 1u) ? nativeT : (1.0 - nativeT);
            const f64 u1 = 1.0 - y;
            const f64 sc = 3.0 * u1 * u1 * y * quadRuledW[1] + 3.0 * u1 * y * y * quadRuledW[2] + y * y * y;
            const auto& A = edges[base].cp;
            const auto& Braw = edges[(base + 2u) % 4u].cp;
            CubicEdge interp;
            for (int j = 0; j < 4; ++j) interp.cp[j] = vmix(A[j], Braw[3 - j], sc);
            d = cubicEdgeTangent(interp, l);
        }
        const Vec3d cr = vcross(tv, vunit(d));
        return vlen(cr) > 256.0 * kEps ? vunit(vcross(vunit(cr), tv)) : Vec3d{0.0, 0.0, 0.0};
    }
    f64 bt[10];
    sides[k].crossField.evalDirInto(nativeT, bt);
    return {bt[3], bt[4], bt[5]};
}

bool SurfacePatch::enclosure(Vec3d& outMin, Vec3d& outMax) const {
    f64 lo[3] = {std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity()};
    f64 hi[3] = {-std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity()};
    auto inc = [&](int k, f64 a, f64 b) {
        if (a < lo[k]) lo[k] = a;
        if (b > hi[k]) hi[k] = b;
    };
    for (const auto& e : rawEdges) {
        if (!e.pieces.empty()) {
            for (const auto& pc : e.pieces) {
                for (const auto& pt : pc) {
                    inc(0, pt.x, pt.x); inc(1, pt.y, pt.y); inc(2, pt.z, pt.z);
                }
            }
        } else {
            for (const auto& pt : e.cp) {
                inc(0, pt.x, pt.x); inc(1, pt.y, pt.y); inc(2, pt.z, pt.z);
            }
        }
    }
    if (quadTranslation) {
        for (int k = 0; k < 3; ++k) {
            f64 minA = vcomp(edges[0].cp[0], k), maxA = minA;
            f64 minB = vcomp(edges[1].cp[0], k), maxB = minB;
            for (int j = 1; j < 4; ++j) {
                const f64 va = vcomp(edges[0].cp[j], k);
                const f64 vb = vcomp(edges[1].cp[j], k);
                minA = std::min(minA, va); maxA = std::max(maxA, va);
                minB = std::min(minB, vb); maxB = std::max(maxB, vb);
            }
            const f64 o = vcomp(edges[0].cp[3], k);
            inc(k, minA + minB - o, maxA + maxB - o);
        }
    } else if (!hasQuadRuled) {
        constexpr int M = 24;
        f64 pad[3] = {0.0, 0.0, 0.0};
        f64 cur[12]{}, prev[12]{}, rib[12]{};
        constexpr f64 inv3 = 1.0 / 3.0;
        auto sampleRibbon = [&](i32 arcSide, auto&& fillRib) {
            std::vector<f64> ts;
            ts.reserve(M + 1 + (hasArcMaps && arcSide >= 0 && static_cast<size_t>(arcSide) < arcMaps.size() ? arcMaps[arcSide].size() : 0));
            for (int i = 0; i <= M; ++i) ts.push_back(static_cast<f64>(i) / static_cast<f64>(M));
            if (hasArcMaps && arcSide >= 0 && static_cast<size_t>(arcSide) < arcMaps.size()) {
                for (const auto& q : arcMaps[arcSide]) ts.push_back(q.t);
            }
            std::sort(ts.begin(), ts.end());
            bool hasPrev = false;
            for (size_t i = 0; i < ts.size(); ++i) {
                if (i > 0 && ts[i] - ts[i - 1] < 1e-12) continue;
                fillRib(ts[i], rib);
                for (int k = 0; k < 3; ++k) {
                    const f64 b0 = rib[k];
                    const f64 b3 = rib[3 + k];
                    const f64 b1 = b0 + rib[6 + k] * inv3;
                    const f64 b2 = b3 - rib[9 + k] * inv3;
                    cur[k] = b0; cur[3 + k] = b1; cur[6 + k] = b2; cur[9 + k] = b3;
                    const f64 mn = std::min({b0, b1, b2, b3});
                    const f64 mx = std::max({b0, b1, b2, b3});
                    if (mn < lo[k]) lo[k] = mn;
                    if (mx > hi[k]) hi[k] = mx;
                    if (hasPrev) {
                        const f64 d0 = std::abs(b0 - prev[k]);
                        const f64 d1 = std::abs(b1 - prev[3 + k]);
                        const f64 d2 = std::abs(b2 - prev[6 + k]);
                        const f64 d3 = std::abs(b3 - prev[9 + k]);
                        const f64 dm = 0.5 * std::max({d0, d1, d2, d3});
                        if (dm > pad[k]) pad[k] = dm;
                    }
                }
                std::memcpy(prev, cur, sizeof(cur));
                hasPrev = true;
            }
        };
        if (n == 4u) {
            sampleRibbon(-1, [&](f64 p, f64 r[12]) { quadRibbonInto(0u, 2u, false, p, r); });
            sampleRibbon(-1, [&](f64 p, f64 r[12]) { quadRibbonInto(3u, 1u, true, p, r); });
        } else if (n == 3u) {
            for (u32 k = 0; k < 3u; ++k) {
                sampleRibbon(static_cast<i32>(k), [&](f64 p, f64 r[12]) { triRibbonInto(k, p, r); });
            }
        } else if (n == 2u) {
            sampleRibbon(0, [&](f64 p, f64 r[12]) { digonRibbonInto(p, r); });
        } else if (n == 5u) {
            for (u32 k = 0; k < 5u; ++k) {
                sampleRibbon(static_cast<i32>(k), [&](f64 p, f64 r[12]) { pentRibbonInto(k, p, r); });
            }
        }
        for (int k = 0; k < 3; ++k) {
            lo[k] -= pad[k];
            hi[k] += pad[k];
        }
    }
    const f64 sc = std::max({1.0, std::abs(lo[0]), std::abs(lo[1]), std::abs(lo[2]),
                             std::abs(hi[0]), std::abs(hi[1]), std::abs(hi[2])});
    const f64 guard = 8192.0 * kEps * sc + std::ldexp(1.0, -100);
    for (int k = 0; k < 3; ++k) {
        if (!std::isfinite(lo[k]) || !std::isfinite(hi[k])) return false;
    }
    outMin = {lo[0] - guard, lo[1] - guard, lo[2] - guard};
    outMax = {hi[0] + guard, hi[1] + guard, hi[2] + guard};
    return true;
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
    if (input.probes < 9 || input.probes > 1024) {
        if (outError) *outError = "SurfaceBuilder: probes must be in [9,1024]";
        return false;
    }
    if (input.maxVertices < 6u || input.maxVertices > 2000000u) {
        if (outError) *outError = "SurfaceBuilder: invalid vertex budget";
        return false;
    }
    if (input.axis > 2u) {
        if (outError) *outError = "SurfaceBuilder: axis must be auto, u or v";
        return false;
    }
    const u32 f = static_cast<u32>(input.edges.size());
    if (f < 2u || f > 5u) {
        if (outError) *outError = "SurfaceBuilder: supported side count is 2, 3, 4 or 5";
        return false;
    }

    for (u32 i = 0; i < f; ++i) {
        const auto& e = input.edges[i];
        for (int k = 0; k < 4; ++k) {
            if (!isFinitePt(e.cp[k])) {
                if (outError) *outError = "SurfaceBuilder: each curve needs four finite 3D control points";
                return false;
            }
        }
        if (!e.pieces.empty()) {
            if (e.knots.size() != e.pieces.size() + 1u || e.knots.front() != 0.0 || e.knots.back() != 1.0) {
                if (outError) *outError = "SurfaceBuilder: pieces require explicit increasing knots from 0 to 1";
                return false;
            }
            for (size_t pi = 0; pi < e.pieces.size(); ++pi) {
                for (int k = 0; k < 4; ++k) {
                    if (!isFinitePt(e.pieces[pi][k])) {
                        if (outError) *outError = "SurfaceBuilder: invalid cubic piece";
                        return false;
                    }
                }
                if (!(e.knots[pi + 1] > e.knots[pi] && std::isfinite(e.knots[pi + 1]))) {
                    if (outError) *outError = "SurfaceBuilder: non-increasing knots";
                    return false;
                }
                if (pi > 0 && !samePt(e.pieces[pi - 1][3], e.pieces[pi][0])) {
                    if (outError) *outError = "SurfaceBuilder: pieces must share exact endpoint coordinates";
                    return false;
                }
            }
            if (!samePt(e.cp[0], e.pieces.front()[0]) || !samePt(e.cp[3], e.pieces.back()[3])) {
                if (outError) *outError = "SurfaceBuilder: piece endpoints disagree with logical side";
                return false;
            }
        }
    }

    for (u32 i = 0; i < f; ++i) {
        const auto& e = input.edges[i];
        if (!samePt(e.cp[3], input.edges[(i + 1u) % f].cp[0])) {
            if (outError) *outError = "SurfaceBuilder: adjacent sides must use the same endpoint coordinates";
            return false;
        }
        if (!(vdist(e.cp[0], e.cp[3]) > 1e-9)) {
            if (outError) *outError = "SurfaceBuilder: degenerate chord at side " + std::to_string(i);
            return false;
        }
    }

    if (input.hasSamples && input.samples.size() != f) {
        if (outError) *outError = "SurfaceBuilder: one sample array per logical side is required";
        return false;
    }

    std::vector<std::vector<CellBoundarySampleInput>> rawSides(f);
    for (u32 sideIdx = 0; sideIdx < f; ++sideIdx) {
        const auto& e = input.edges[sideIdx];
        if (input.hasSamples) {
            rawSides[sideIdx] = input.samples[sideIdx];
        } else {
            auto sampPiece = [&](const std::array<Vec3d, 4>& pc, std::vector<spline_sampling::SampledCubicPoint>& pts) {
                const Vec3d ha = vsub(pc[1], pc[0]);
                const Vec3d hb = vsub(pc[2], pc[3]);
                spline_sampling::sampleCubicSegment(pc[0], pc[3], ha, hb, static_cast<f64>(input.angleMax), pts);
            };
            if (e.pieces.empty()) {
                std::vector<spline_sampling::SampledCubicPoint> pts;
                sampPiece(e.cp, pts);
                rawSides[sideIdx].reserve(pts.size());
                for (const auto& q : pts) {
                    CellBoundarySampleInput s;
                    s.t = q.t;
                    s.position = q.position;
                    s.hasTangent = true;
                    s.exactTangent = q.exactTangent;
                    rawSides[sideIdx].push_back(std::move(s));
                }
            } else {
                for (size_t pi = 0; pi < e.pieces.size(); ++pi) {
                    const f64 k0 = e.knots[pi];
                    const f64 dk = e.knots[pi + 1] - k0;
                    std::vector<spline_sampling::SampledCubicPoint> pts;
                    sampPiece(e.pieces[pi], pts);
                    for (size_t si = 0; si < pts.size(); ++si) {
                        if (pi > 0 && si == 0) continue;
                        const auto& q = pts[si];
                        CellBoundarySampleInput s;
                        s.t = (si + 1 == pts.size()) ? e.knots[pi + 1] : (k0 + dk * q.t);
                        s.position = q.position;
                        s.hasTangent = true;
                        s.exactTangent = q.exactTangent;
                        rawSides[sideIdx].push_back(std::move(s));
                    }
                }
            }
        }
        auto& list = rawSides[sideIdx];
        if (list.size() < 2) {
            if (outError) *outError = "SurfaceBuilder: each side requires both endpoint samples";
            return false;
        }
        for (size_t j = 0; j < list.size(); ++j) {
            auto& q = list[j];
            if (!std::isfinite(q.t) || q.t < 0.0 || q.t > 1.0 || !isFinitePt(q.position)) {
                if (outError) *outError = "SurfaceBuilder: sample requires native t and finite position (" + std::to_string(sideIdx) + ":" + std::to_string(j) + ")";
                return false;
            }
            if (q.hasTangent && !isFinitePt(q.exactTangent)) {
                if (outError) *outError = "SurfaceBuilder: invalid sample tangent";
                return false;
            }
        }
        if (list.front().t != 0.0 || list.back().t != 1.0) {
            if (outError) *outError = "SurfaceBuilder: sample parameters must include exact 0 and 1";
            return false;
        }
        if (!samePt(list.front().position, e.cp[0]) || !samePt(list.back().position, e.cp[3])) {
            if (outError) *outError = "SurfaceBuilder: sample endpoints disagree with curve endpoints";
            return false;
        }
        for (size_t j = 0; j < list.size(); ++j) {
            if (j > 0 && (!(list[j].t > list[j - 1].t) || vdist(list[j].position, list[j - 1].position) == 0.0)) {
                if (outError) *outError = "SurfaceBuilder: samples must be strictly ordered and spatially distinct";
                return false;
            }
            if (!list[j].hasTangent) {
                const Vec3d tv = cubicEdgeTangent(e, list[j].t);
                const f64 tl = vlen(tv);
                list[j].exactTangent = tl != 0.0 ? vmul(tv, 1.0 / tl) : Vec3d{0.0, 0.0, 0.0};
                list[j].hasTangent = true;
            }
        }
        if (!e.pieces.empty()) {
            for (size_t ki = 1; ki + 1 < e.knots.size(); ++ki) {
                const f64 kn = e.knots[ki];
                bool found = false;
                for (const auto& q : list) {
                    if (std::abs(q.t - kn) < 1e-12) { found = true; break; }
                }
                if (!found) {
                    if (outError) *outError = "SurfaceBuilder: missing original piece-junction sample; builder will not insert it";
                    return false;
                }
            }
        }
    }

    for (u32 i = 0; i < f; ++i) {
        auto& a = rawSides[i].back();
        auto& b = rawSides[(i + 1u) % f].front();
        if (a.hasKey && b.hasKey && a.key != b.key) {
            if (outError) *outError = "SurfaceBuilder: conflicting keys at a shared corner";
            return false;
        }
        if (!a.hasKey && b.hasKey) { a.hasKey = true; a.key = b.key; }
        if (!b.hasKey && a.hasKey) { b.hasKey = true; b.key = a.key; }
    }

    const std::vector<Vec2d> dom = builderDomain(f);
    std::vector<std::vector<PreparedSideSample>> sides(f);
    std::vector<std::vector<u32>> ids(f);
    std::vector<f64> bUV;
    std::vector<f64> bPos;
    std::vector<u8> bKeyPresent;
    std::vector<std::string> bKeys;

    for (u32 k = 0; k < f; ++k) {
        f64 sAcc = 0.0;
        const auto& src = rawSides[k];
        auto& list = sides[k];
        auto& idList = ids[k];
        list.reserve(src.size());
        idList.reserve(src.size());
        for (size_t i = 0; i < src.size(); ++i) {
            if (i > 0) sAcc += vdist(src[i].position, src[i - 1].position);
            PreparedSideSample ps;
            ps.t = src[i].t;
            ps.bezierT = src[i].t;
            ps.p = src[i].position;
            ps.exactTangent = src[i].exactTangent;
            ps.s = sAcc;
            ps.hasKey = src[i].hasKey;
            ps.key = src[i].key;
            list.push_back(std::move(ps));
        }
        if (!(sAcc > 0.0)) {
            if (outError) *outError = "SurfaceBuilder: degenerate perimeter side";
            return false;
        }
        if (f != 4u) {
            for (size_t i = 0; i < list.size(); ++i) {
                list[i].t = (i + 1 == list.size()) ? 1.0 : (list[i].s / sAcc);
            }
        }
        for (size_t i = 0; i + 1 < list.size(); ++i) {
            idList.push_back(static_cast<u32>(bUV.size() / 2u));
            const f64 o = list[i].t;
            if (f == 2u) {
                bUV.push_back(k ? (1.0 - o) : o);
                bUV.push_back((k ? 1.0 : -1.0) * o * (1.0 - o));
            } else {
                const auto& d0 = dom[k];
                const auto& d1 = dom[(k + 1u) % f];
                bUV.push_back(d0.x + (d1.x - d0.x) * o);
                bUV.push_back(d0.y + (d1.y - d0.y) * o);
            }
            bPos.push_back(list[i].p.x);
            bPos.push_back(list[i].p.y);
            bPos.push_back(list[i].p.z);
            bKeyPresent.push_back(list[i].hasKey ? 1u : 0u);
            bKeys.push_back(list[i].key);
        }
    }
    for (u32 k = 0; k < f; ++k) ids[k].push_back(ids[(k + 1u) % f][0]);

    std::vector<u32> counts(f);
    for (u32 k = 0; k < f; ++k) counts[k] = static_cast<u32>(sides[k].size() - 1u);
    const u32 B = static_cast<u32>(bKeys.size());
    if (B > input.maxVertices) {
        if (outError) *outError = "SurfaceBuilder: perimeter exceeds vertex budget";
        return false;
    }
    {
        std::unordered_set<std::string> seenKeys;
        seenKeys.reserve(B);
        for (u32 i = 0; i < B; ++i) {
            if (bKeyPresent[i]) {
                if (!seenKeys.insert(bKeys[i]).second) {
                    if (outError) *outError = "SurfaceBuilder: one boundary key refers to multiple points within a cell";
                    return false;
                }
            }
        }
    }

    SurfacePatchOptions pOpts{};
    pOpts.interactive = input.preview;
    if (f != 4u) {
        pOpts.arcMaps.resize(f);
        for (u32 k = 0; k < f; ++k) {
            pOpts.arcMaps[k].reserve(sides[k].size());
            for (const auto& q : sides[k]) pOpts.arcMaps[k].push_back({q.t, q.bezierT});
        }
    }
    SurfacePatch kernel;
    if (!SurfacePatch::make(input.edges, pOpts, kernel, outError)) {
        return false;
    }

    f64 area = 0.0;
    if (f == 2u) {
        f64 acc = 0.0;
        for (size_t i = 0; i < bUV.size(); i += 2) {
            acc += bUV[i] * bUV[(i + 3) % bUV.size()] - bUV[i + 1] * bUV[(i + 2) % bUV.size()];
        }
        area = std::abs(acc) * 0.5;
    } else if (f == 3u) {
        area = 0.5;
    } else if (f == 4u) {
        area = 1.0;
    } else {
        area = static_cast<f64>(f) * std::sin(kTwoPi / static_cast<f64>(f)) * 0.5;
    }

    bool flat = isFlatConvex(input.edges);
    if (flat) {
        for (u32 k = 0; k < f && flat; ++k) {
            const Vec3d d = vsub(input.edges[k].cp[3], input.edges[k].cp[0]);
            f64 prev = -std::numeric_limits<f64>::infinity();
            for (const auto& q : sides[k]) {
                const f64 pr = vdot(vsub(q.p, input.edges[k].cp[0]), d);
                if (!(pr > prev)) { flat = false; break; }
                prev = pr;
            }
        }
    }

    // Tessellate
    const f64 thetaMax = clampD(static_cast<f64>(input.angleMax), 1.0, 180.0) * kPi / 180.0;
    const u32 maxV = input.maxVertices;
    const u32 budget = maxV > B ? (maxV - B) : 0u;
    f64 tmp[3]{};

    std::vector<f64> outUv;
    std::vector<f64> outPos;
    std::vector<u32> outIndices;
    std::string method;
    bool limited = false;

    if (flat) {
        outUv = bUV;
        outPos = bPos;
        if (B == 3u) {
            outIndices = {0u, 1u, 2u};
            method = "flat-single";
        } else if (B == 4u) {
            outIndices = {0u, 1u, 2u, 0u, 2u, 3u};
            method = "flat-quad";
        } else {
            if (!earClipFlat(bUV, outIndices, outError)) return false;
            method = "flat-preserved-boundary";
        }
    } else if (f == 4u) {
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
        const u32 Mu = static_cast<u32>(std::min(128.0, std::max(1.0, std::ceil(sumTU * 1.15 / thetaMax))));
        const u32 Mv = static_cast<u32>(std::min(128.0, std::max(1.0, std::ceil(sumTV * 1.15 / thetaMax))));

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
            std::vector<u32> rev2(ids[2].rbegin(), ids[2].rend());
            stitchStripParam(ids[0].data(), ids[0].size(), tB.data(), rev2.data(), rev2.size(), tT.data(), emit);
            outUv = bUV;
            outPos = bPos;
            method = "strip-u";
        } else if (counts[0] == 1u && counts[2] == 1u && Mu <= 1u && Mv <= std::max(counts[1], counts[3])) {
            std::vector<u32> rev3(ids[3].rbegin(), ids[3].rend());
            stitchStripParam(ids[1].data(), ids[1].size(), tR.data(), rev3.data(), rev3.size(), tL.data(), emit);
            outUv = bUV;
            outPos = bPos;
            method = "strip-v";
        } else if (counts[0] == counts[2] && counts[1] == counts[3] && counts[0] >= Mu && counts[1] >= Mv &&
                   static_cast<u64>(counts[0] - 1u) * static_cast<u64>(counts[1] - 1u) <= budget) {
            const u32 nx = counts[0], ny = counts[1];
            const u32 V = B + (nx - 1u) * (ny - 1u);
            outUv.resize(2u * V);
            outPos.resize(3u * V);
            std::copy(bUV.begin(), bUV.end(), outUv.begin());
            std::copy(bPos.begin(), bPos.end(), outPos.begin());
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
            outUv = bUV;
            outPos = bPos;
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
                const u32 maxPerRail = M > 1u ? std::max<u32>(2u, static_cast<u32>(budget / (M - 1u)) + 1u) : 128u;
                std::vector<Rail> rails;
                rails.reserve(M + 1u);
                for (size_t k = 0; k <= M; ++k) {
                    const size_t i0 = pairs[k].iA, i2 = pairs[k].iB;
                    if (k == 0) rails.push_back({leftIds, tL, i0, i2});
                    else if (k == M) rails.push_back({rightIds, tR, i0, i2});
                    else {
                        const f64 u0 = tB[i0], u1 = tT[i2], uAvg = 0.5 * (u0 + u1);
                        const u32 want = static_cast<u32>(std::min<i32>(128, std::max<i32>({2, static_cast<i32>(Mv), jsRoundPos(static_cast<f64>(counts[3]) + (static_cast<f64>(counts[1]) - static_cast<f64>(counts[3])) * uAvg)})));
                        const u32 nv = std::min(want, maxPerRail);
                        if (nv < want) limited = true;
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
                const u32 maxPerRail = M > 1u ? std::max<u32>(2u, static_cast<u32>(budget / (M - 1u)) + 1u) : 128u;
                std::vector<Rail> rails;
                rails.reserve(M + 1u);
                for (size_t k = 0; k <= M; ++k) {
                    const size_t j0 = pairs[k].iA, j1 = pairs[k].iB;
                    if (k == 0) rails.push_back({ids[0], tB, j0, j1});
                    else if (k == M) rails.push_back({topIds, tT, j0, j1});
                    else {
                        const f64 v0 = tL[j0], v1 = tR[j1], vAvg = 0.5 * (v0 + v1);
                        const u32 want = static_cast<u32>(std::min<i32>(128, std::max<i32>({2, static_cast<i32>(Mu), jsRoundPos(static_cast<f64>(counts[0]) + (static_cast<f64>(counts[2]) - static_cast<f64>(counts[0])) * vAvg)})));
                        const u32 nu = std::min(want, maxPerRail);
                        if (nu < want) limited = true;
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
            u32 capU = static_cast<u32>(std::min<i32>(128, std::max<i32>({2, static_cast<i32>(Mu), jsRoundPos(0.5 * (counts[0] + counts[2]))})));
            u32 capV = static_cast<u32>(std::min<i32>(128, std::max<i32>({2, static_cast<i32>(Mv), jsRoundPos(0.5 * (counts[1] + counts[3]))})));
            while (static_cast<u64>(capU - 1u) * static_cast<u64>(capV - 1u) > budget && (capU > 2u || capV > 2u)) {
                if (capU >= capV && capU > 2u) --capU;
                else if (capV > 2u) --capV;
                limited = true;
            }
            const auto xs = distributeParams(cdfU, capU, &tB, &tT);
            const auto ys = distributeParams(cdfV, capV, &tL, &tR);
            const u32 ixC = capU - 1u, iyC = capV - 1u;
            const u32 V = B + ixC * iyC;
            outUv.resize(2u * V);
            outPos.resize(3u * V);
            std::copy(bUV.begin(), bUV.end(), outUv.begin());
            std::copy(bPos.begin(), bPos.end(), outPos.begin());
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
            Mside[i] = static_cast<u32>(std::min(96.0, std::max(1.0, std::ceil(turnSide[i] * 1.15 / thetaMax))));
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
            emit(ids[0][0], ids[1][0], ids[2][0]);
            outUv = bUV; outPos = bPos;
            method = "tri-single";
        } else if (M <= 1u && onesCount == 2u) {
            const u32 curved = counts[0] > 1u ? 0u : (counts[1] > 1u ? 1u : 2u);
            const u32 oppV = ids[(curved + 2u) % 3u][0];
            for (size_t i = 0; i + 1 < ids[curved].size(); ++i) emit(ids[curved][i], ids[curved][i + 1], oppV);
            outUv = bUV; outPos = bPos;
            method = "tri-fan";
        } else if (usePolar) {
            const auto& rightIds = ids[axA];
            std::vector<u32> leftIds(ids[axC].rbegin(), ids[axC].rend());
            const auto& baseIds = ids[axB];
            auto rFracAt = [&](size_t k) -> f64 {
                const auto& pr = polarPairs[k];
                return std::max(static_cast<f64>(k) / static_cast<f64>(Nrows), 0.5 * (tR[pr.iA] + tL[pr.iB]));
            };
            auto estInt = [&](f64 sc) -> u64 {
                u64 tot = 0;
                for (size_t k = 1; k < Nrows; ++k) {
                    const i32 mk = std::max<i32>(1, std::min<i32>(static_cast<i32>(cBase), jsRoundPos(rFracAt(k) * cBase * sc)));
                    tot += static_cast<u64>(mk - 1);
                }
                return tot;
            };
            f64 sc = 1.0;
            if (estInt(1.0) > budget) {
                f64 lo = 0.0, hi = 1.0;
                for (int it = 0; it < 16; ++it) {
                    const f64 mid = 0.5 * (lo + hi);
                    if (estInt(mid) <= budget) lo = mid;
                    else hi = mid;
                }
                sc = lo;
                limited = true;
            }
            outUv = bUV; outPos = bPos;
            struct Row { std::vector<u32> ids; std::vector<f64> ts; size_t iR, iL; };
            std::vector<Row> rows;
            rows.reserve(Nrows + 1u);
            for (size_t k = 0; k <= Nrows; ++k) {
                if (k == 0) rows.push_back({{rightIds[0]}, {0.5}, 0, 0});
                else if (k == Nrows) rows.push_back({baseIds, tBase, counts[axA], counts[axC]});
                else {
                    const size_t iR = polarPairs[k].iA, iL = polarPairs[k].iB;
                    const u32 idR = rightIds[iR], idL = leftIds[iL];
                    const f64 uR = bUV[2u * idR], vR = bUV[2u * idR + 1u];
                    const f64 uL = bUV[2u * idL], vL = bUV[2u * idL + 1u];
                    const u32 mk = static_cast<u32>(std::max<i32>(1, std::min<i32>(static_cast<i32>(cBase), jsRoundPos(rFracAt(k) * cBase * sc))));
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
            u32 K = static_cast<u32>(std::min<i32>(96, std::max<i32>({2, static_cast<i32>(M), jsRoundPos(static_cast<f64>(counts[0] + counts[1] + counts[2]) / 3.0)})));
            while (K > 2u && static_cast<u64>(K - 2u) * static_cast<u64>(K - 1u) / 2u > budget) {
                --K;
                limited = true;
            }
            if (K == 2u || budget < 1u) {
                const u32 V = B + 1u;
                outUv.resize(2u * V); outPos.resize(3u * V);
                std::copy(bUV.begin(), bUV.end(), outUv.begin());
                std::copy(bPos.begin(), bPos.end(), outPos.begin());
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
                std::copy(bUV.begin(), bUV.end(), outUv.begin());
                std::copy(bPos.begin(), bPos.end(), outPos.begin());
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
        u32 Mv = static_cast<u32>(std::min(64.0, std::max(1.0, std::ceil(sumTV * 1.15 / thetaMax))));
        u32 nu = static_cast<u32>(std::min<i32>(128, std::max<i32>({2, static_cast<i32>(std::ceil(sumTU * 1.15 / thetaMax)), jsRoundPos(0.5 * (counts[0] + counts[1]))})));
        while (Mv > 1u && static_cast<u64>(Mv - 1u) * static_cast<u64>(nu - 1u) > budget) {
            if (nu > Mv && nu > 2u) --nu;
            else --Mv;
            limited = true;
        }
        std::vector<f64> t0(sides[0].size()), t1(sides[1].size());
        for (size_t i = 0; i < sides[0].size(); ++i) t0[i] = sides[0][i].t;
        for (size_t i = 0; i < sides[1].size(); ++i) t1[i] = 1.0 - sides[1][sides[1].size() - 1 - i].t;
        std::vector<u32> rev1(ids[1].rbegin(), ids[1].rend());

        outUv = bUV; outPos = bPos;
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
        const u32 pBudget = std::max<u32>(1u, budget);
        u32 R = static_cast<u32>(std::min<i32>(48, std::max<i32>({1, static_cast<i32>(std::ceil(maxRad * 1.15 / thetaMax)), jsRoundPos(avgS * 0.75)})));
        while (R > 1u && 1u + 5u * ((R - 1u) * R) / 2u > pBudget) {
            --R;
            limited = true;
        }
        const u32 V = B + 1u + 5u * ((R - 1u) * R) / 2u;
        outUv.resize(2u * V); outPos.resize(3u * V);
        std::copy(bUV.begin(), bUV.end(), outUv.begin());
        std::copy(bPos.begin(), bPos.end(), outPos.begin());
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
    out.n = f;
    out.positions = std::move(outPos);
    out.uv = std::move(outUv);
    out.indices = std::move(outIndices);
    out.boundaryCount = B;
    out.boundaryKeyPresent = std::move(bKeyPresent);
    out.boundaryKeys = std::move(bKeys);
    out.sideIndices = std::move(ids);
    out.preparedSides = std::move(sides);
    out.domain = dom;
    out.area = area;
    out.flat = flat;
    out.limited = limited;
    out.angleMax = input.angleMax;
    out.probeBudget = input.probes;
    out.algorithm = kAlgoNames[f];
    out.method = std::move(method);
    out.parameterization = (f == 2u) ? "digon-arc-length-lens" : ((f == 4u) ? "bezier" : "polyline-arc-length");
    out.patch = std::move(kernel);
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

    bool translate = true;
    for (size_t i = 0; i < 2 && translate; ++i) {
        const auto& A = edges[i];
        const auto& B = edges[i + 2];
        const Vec3d D = vsub(B[3], A[0]);
        const f64 scale = std::max({length(D), length(vsub(A[3], A[0])), 1e-30});
        for (int k = 0; k < 4; ++k) {
            if (length(vsub(vsub(B[3 - k], A[k]), D)) > scale * 1e-12) {
                translate = false;
                break;
            }
        }
    }
    if (translate) {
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

    auto lineW = [&](const std::array<Vec3d, 4>& e, std::array<f64, 4>& w) -> bool {
        const Vec3d d = vsub(e[3], e[0]);
        const f64 l2 = vdot(d, d);
        if (l2 <= 1e-24) return false;
        for (int k = 0; k < 4; ++k) w[k] = vdot(vsub(e[k], e[0]), d) / l2;
        if (w[1] < -1e-12 || w[2] > 1.0 + 1e-12 || w[2] < w[1]) return false;
        const f64 tol = std::sqrt(l2) * 1e-10;
        for (int k = 0; k < 4; ++k) {
            if (length(vsub(vsub(e[k], e[0]), vmul(d, w[k]))) > tol) return false;
        }
        return true;
    };

    for (u8 base = 0; base < 2u; ++base) {
        std::array<f64, 4> aW{}, bW{};
        const auto& eA = edges[(base + 1u) % 4u];
        const auto& eBRaw = edges[(base + 3u) % 4u];
        const std::array<Vec3d, 4> eB{eBRaw[3], eBRaw[2], eBRaw[1], eBRaw[0]};
        if (lineW(eA, aW) && lineW(eB, bW)) {
            bool match = true;
            for (int k = 0; k < 4; ++k) {
                if (std::abs(aW[k] - bW[k]) >= 1e-10) { match = false; break; }
            }
            if (match) {
                out.mode = 1u;
                out.base = base;
                out.hasW = true;
                out.w = aW;
                out.flat = false;
                return true;
            }
        }
    }
    return false;
}

// =============================================================================
// orientSurface
// =============================================================================

bool orientSurfaceF64(const f64* positions, u32 vertCount, u32* indices, u32 triCount,
                      bool closed, OrientSurfaceReport& outReport, u8* outFlips,
                      const i32* faceGroups, std::string* outError) {
    return orientSurfaceImpl(positions, vertCount, indices, triCount, closed, outReport, outFlips, faceGroups, outError);
}

bool orientSurfaceF32(const f32* positions, u32 vertCount, u32* indices, u32 triCount,
                      bool closed, OrientSurfaceReport& outReport, u8* outFlips,
                      const i32* faceGroups, std::string* outError) {
    return orientSurfaceImpl(positions, vertCount, indices, triCount, closed, outReport, outFlips, faceGroups, outError);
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
    std::unordered_map<u32, std::vector<EdgeSamplePoint>> localSampleCache;

    auto sampleEdge = [&](u32 segIdx, bool reversed) -> std::vector<EdgeSamplePoint> {
        const std::vector<EdgeSamplePoint>* base = nullptr;
        if (options.edgeSamples) {
            auto it = options.edgeSamples->find(segIdx);
            if (it != options.edgeSamples->end() && it->second.size() >= 2u) base = &it->second;
        }
        if (!base) {
            auto it = localSampleCache.find(segIdx);
            if (it != localSampleCache.end()) {
                base = &it->second;
            } else {
                std::vector<EdgeSamplePoint> list;
                std::array<Vec3d, 4> cp{};
                if (segmentControlPoints(cage, segIdx, cp)) {
                    const auto& seg = cage.segments[segIdx];
                    if (spline_sampling::isStraightCubic(cp[0], cp[3], seg.ha, seg.hb)) {
                        list.push_back({0.0, cp[0], cellSampleTangent(cp, 0.0), 0u, false, false});
                        list.push_back({1.0, cp[3], cellSampleTangent(cp, 1.0), 1u, false, false});
                    } else {
                        const f64 ang = (seg.approxAngle.has_value() && std::isfinite(*seg.approxAngle) && *seg.approxAngle > 0.0)
                            ? clampD(std::floor(*seg.approxAngle + 0.5), 1.0, 180.0)
                            : static_cast<f64>(defaultAngle);
                        const Vec3d rel[4] = {{0.0, 0.0, 0.0}, vsub(cp[1], cp[0]), vsub(cp[2], cp[0]), vsub(cp[3], cp[0])};
                        std::vector<spline_sampling::AdaptiveBreak> brks;
                        spline_sampling::adaptiveCubicBreaks(rel, ang, brks);
                        list.reserve(brks.size());
                        for (size_t idx = 0; idx < brks.size(); ++idx) {
                            const f64 t = brks[idx].t;
                            const bool st = (brks[idx].flags & spline_sampling::kBreakFlagStationary) != 0u;
                            const bool pl = (brks[idx].flags & spline_sampling::kBreakFlagPrecisionLimited) != 0u;
                            list.push_back({t, spline_sampling::cubicPoint(cp.data(), t), cellSampleTangent(cp, t),
                                            static_cast<u32>(idx), st, pl});
                        }
                    }
                }
                auto [ins, _] = localSampleCache.emplace(segIdx, std::move(list));
                base = &ins->second;
            }
        }
        std::vector<EdgeSamplePoint> result;
        result.reserve(base->size());
        if (reversed) {
            for (size_t i = base->size(); i > 0; --i) {
                EdgeSamplePoint pt = (*base)[i - 1];
                pt.t = 1.0 - pt.t;
                pt.tangent = vmul(pt.tangent, -1.0);
                result.push_back(pt);
            }
        } else {
            result = *base;
        }
        return result;
    };

    struct SideRange {
        std::vector<EdgeSamplePoint> samples;
        std::vector<u32> keys;
        std::vector<SplineCellEdgeRef> refs;
        i32 patchSide = -1;
    };
    struct CellLoop {
        std::vector<EdgeSamplePoint> samples;
        std::vector<u32> keys;
        std::vector<SideRange> sideRanges;
    };

    std::unordered_map<std::string, u32> bMap;
    std::vector<std::string> bKeyByVert;
    std::vector<CellLoop> loops;
    loops.reserve(fill.loops.size());

    for (const auto& loopRefs : fill.loops) {
        CellLoop cl;
        for (const auto& ref : loopRefs) {
            if (ref.edge >= cage.segments.size()) {
                if (outError) *outError = "Surface Builder: missing segment " + std::to_string(ref.edge);
                return false;
            }
            const auto& seg = cage.segments[ref.edge];
            const auto cList = sampleEdge(ref.edge, ref.reversed);
            const std::string& vStartId = cage.vertices[ref.reversed ? seg.b : seg.a].id;
            const std::string& vEndId = cage.vertices[ref.reversed ? seg.a : seg.b].id;
            SideRange sr;
            sr.refs.push_back(ref);
            sr.samples.reserve(cList.size());
            sr.keys.reserve(cList.size());
            for (size_t i = 0; i < cList.size(); ++i) {
                const auto& pt = cList[i];
                const bool isFirst = (i == 0);
                const bool isLast = (i + 1 == cList.size());
                std::string key;
                if (isFirst) key = "v:" + vStartId;
                else if (isLast) key = "v:" + vEndId;
                else key = "s:" + seg.id + ":" + std::to_string(pt.index);
                auto it = bMap.find(key);
                u32 vIdx = 0u;
                if (it == bMap.end()) {
                    vIdx = static_cast<u32>(out.positions.size() / 3u);
                    bMap.emplace(key, vIdx);
                    out.boundary.emplace_back(key, vIdx);
                    out.positions.push_back(pt.p.x);
                    out.positions.push_back(pt.p.y);
                    out.positions.push_back(pt.p.z);
                    bKeyByVert.push_back(key);
                } else {
                    vIdx = it->second;
                }
                sr.samples.push_back(pt);
                sr.keys.push_back(vIdx);
                if (!(!cl.samples.empty() && i == 0)) {
                    cl.samples.push_back(pt);
                    cl.keys.push_back(vIdx);
                }
            }
            cl.sideRanges.push_back(std::move(sr));
        }
        if (cl.samples.size() > 1 && vdist(cl.samples.front().p, cl.samples.back().p) < 1e-8) {
            cl.samples.pop_back();
            cl.keys.pop_back();
        }
        if (cl.samples.size() < 3) {
            if (outError) *outError = "Surface Builder: cell boundary is degenerate";
            return false;
        }
        loops.push_back(std::move(cl));
    }

    const u32 S = static_cast<u32>(out.positions.size() / 3u);

    auto computeCrossTangents = [&](const SurfaceCellBuildOutput* builtPatch) {
        if (!options.wantedCreaseEdges || options.wantedCreaseEdges->empty()) return;
        Vec3d planeNormal{};
        std::vector<std::unordered_map<std::string, f64>> sideBezByKey;
        if (!builtPatch) {
            std::vector<Vec3d> allPts;
            for (const auto& lp : loops) {
                for (const auto& s : lp.samples) allPts.push_back(s.p);
            }
            planeNormal = patchPlane(allPts);
        } else {
            sideBezByKey.resize(builtPatch->preparedSides.size());
            for (size_t k = 0; k < builtPatch->preparedSides.size(); ++k) {
                for (const auto& ps : builtPatch->preparedSides[k]) {
                    if (ps.hasKey) sideBezByKey[k].emplace(ps.key, ps.bezierT);
                }
            }
        }
        for (const auto& lp : loops) {
            for (const auto& side : lp.sideRanges) {
                if (side.refs.empty()) continue;
                const u32 edgeIdx = side.refs[0].edge;
                const bool reversed = side.refs[0].reversed;
                if (!options.wantedCreaseEdges->contains(edgeIdx)) continue;
                std::array<Vec3d, 4> cpArr{};
                segmentControlPoints(cage, edgeIdx, cpArr);
                CubicEdge cpEdge;
                cpEdge.cp = cpArr;
                const size_t nIntervals = side.samples.size() > 0 ? side.samples.size() - 1u : 0u;
                std::vector<f64> values(nIntervals * kPatchProbeWords, 0.0);
                for (size_t i = 1; i < side.samples.size(); ++i) {
                    const auto& a = side.samples[i - 1];
                    const auto& b = side.samples[i];
                    const u32 interval = std::min(a.index, b.index);
                    const f64 tMin = std::min(a.t, b.t);
                    const f64 tMax = std::max(a.t, b.t);
                    f64 aBez = 0.0, bBez = 1.0;
                    if (builtPatch && side.patchSide >= 0 && static_cast<size_t>(side.patchSide) < sideBezByKey.size()) {
                        const auto& mp = sideBezByKey[static_cast<size_t>(side.patchSide)];
                        auto itA = mp.find(bKeyByVert[side.keys[i - 1]]);
                        auto itB = mp.find(bKeyByVert[side.keys[i]]);
                        if (itA != mp.end()) aBez = itA->second;
                        if (itB != mp.end()) bBez = itB->second;
                    }
                    for (u32 probe = 0; probe < kPatchProbeCount; ++probe) {
                        const f64 fraction = static_cast<f64>(probe + 1u) / static_cast<f64>(kPatchProbeCount + 1u);
                        const size_t off = static_cast<size_t>(interval) * kPatchProbeWords + static_cast<size_t>(probe) * 3u;
                        if (off + 2u >= values.size()) continue;
                        if (!builtPatch) {
                            const f64 t = (1.0 - fraction) * tMin + fraction * tMax;
                            const Vec3d seam = cubicEdgeTangent(cpEdge, reversed ? (1.0 - t) : t);
                            const Vec3d transverse = patchUnit(vcross(planeNormal, patchUnit(seam)));
                            values[off] = transverse.x;
                            values[off + 1] = transverse.y;
                            values[off + 2] = transverse.z;
                        } else if (side.patchSide >= 0) {
                            const f64 along = reversed ? (1.0 - fraction) : fraction;
                            const f64 nativeT = aBez + (bBez - aBez) * along;
                            builtPatch->patch.boundaryTransverseInto(static_cast<u32>(side.patchSide), nativeT, values.data() + off);
                        }
                    }
                }
                out.crossTangents.emplace(edgeIdx, std::move(values));
            }
        }
    };

    // Fast path 1: planar 4-vertex flat quad -> two triangles
    ClassifiedQuad flatCheck{};
    if (fill.planar && loops.size() == 1u && loops[0].keys.size() == 4u &&
        classifySurfaceCell(cage, fill, flatCheck) && flatCheck.flat) {
        const auto& ids = loops[0].keys;
        out.indices = {ids[0], ids[1], ids[2], ids[0], ids[2], ids[3]};
        out.report.builder = "frame-planar";
        out.report.algorithm = "planar-two-triangles";
        out.report.sides = 4u;
        out.report.loops = 1u;
        out.report.holes = 0u;
        out.report.boundary = 4u;
        out.report.interior = 0u;
        out.report.triangles = 2u;
        computeCrossTangents(nullptr);
        return true;
    }

    // Check folded planar loop
    bool folded = false;
    if (fill.planar && loops.size() == 1u && fill.loops[0].size() <= 5u) {
        std::vector<Vec3d> pts;
        pts.reserve(loops[0].samples.size());
        for (const auto& s : loops[0].samples) pts.push_back(s.p);
        folded = isOuterLoopFolded(pts);
    }
    out.folded = folded;

    // Fast path 2: planar triangulation (with curved fallback on failure for 1-loop 2..5 sides)
    if ((fill.planar || loops.size() > 1u) && !folded) {
        std::vector<std::vector<Vec3d>> lpPos(loops.size());
        std::vector<std::vector<u32>> lpIds(loops.size());
        u32 totalBoundary = 0u;
        for (size_t li = 0; li < loops.size(); ++li) {
            lpPos[li].reserve(loops[li].samples.size());
            for (const auto& s : loops[li].samples) lpPos[li].push_back(s.p);
            lpIds[li] = loops[li].keys;
            totalBoundary += static_cast<u32>(loops[li].keys.size());
        }
        std::vector<u32> planarIndices;
        fast_patch::PlanarTriangulationStats pStats{};
        std::string planarErr;
        if (fast_patch::triangulatePlanarLoops3D(lpPos, lpIds, planarIndices, &planarErr, &pStats, nullptr)) {
            out.indices = std::move(planarIndices);
            out.report.builder = "frame-planar";
            out.report.algorithm = "planar-even-odd";
            out.report.sides = fill.sides;
            out.report.loops = static_cast<u32>(loops.size());
            out.report.holes = static_cast<u32>(loops.size() - 1u);
            out.report.boundary = totalBoundary;
            out.report.interior = 0u;
            out.report.triangles = static_cast<u32>(out.indices.size() / 3u);
            out.report.preservedCollinearSamples = pStats.preservedCollinearSamples;
            out.report.boundaryChordSplits = pStats.boundaryChordSplits;
            computeCrossTangents(nullptr);
            return true;
        }
        if (loops.size() != 1u || fill.loops[0].size() < 2u || fill.loops[0].size() > 5u) {
            if (outError) *outError = planarErr.empty() ? "SurfaceBuilder: invalid or intersecting planar contours" : planarErr;
            return false;
        }
        out.folded = true;
    }

    // Nonplanar cell: merge collinear straight spans on outer loop
    struct MergedSide {
        std::array<Vec3d, 4> cp{};
        std::vector<size_t> partIndices; // indices into loops[0].sideRanges
        std::vector<SplineCellEdgeRef> refs;
        std::vector<EdgeSamplePoint> samples;
        std::vector<u32> keys;
    };

    auto& outer = loops[0];
    std::vector<MergedSide> merged;
    merged.reserve(outer.sideRanges.size());
    for (size_t i = 0; i < outer.sideRanges.size(); ++i) {
        const auto& sr = outer.sideRanges[i];
        const auto& ref = sr.refs[0];
        std::array<Vec3d, 4> cp{};
        segmentControlPoints(cage, ref.edge, cp);
        if (ref.reversed) cp = {cp[3], cp[2], cp[1], cp[0]};
        MergedSide ms;
        ms.cp = cp;
        ms.partIndices = {i};
        ms.refs = sr.refs;
        ms.samples = sr.samples;
        ms.keys = sr.keys;
        merged.push_back(std::move(ms));
    }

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
            d.partIndices = merged[e].partIndices;
            d.partIndices.insert(d.partIndices.end(), merged[t].partIndices.begin(), merged[t].partIndices.end());
            d.refs = merged[e].refs;
            d.refs.insert(d.refs.end(), merged[t].refs.begin(), merged[t].refs.end());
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

    for (size_t sideIdx = 0; sideIdx < merged.size(); ++sideIdx) {
        auto& ms = merged[sideIdx];
        for (size_t pi : ms.partIndices) {
            outer.sideRanges[pi].patchSide = static_cast<i32>(sideIdx);
        }
        if (ms.partIndices.size() > 1u) {
            const Vec3d c0 = ms.cp[0];
            const Vec3d dVec = vsub(ms.cp[3], c0);
            const f64 d2 = vdot(dVec, dVec);
            const Vec3d dUnit = vlen(dVec) > 1e-12 ? vmul(dVec, 1.0 / vlen(dVec)) : Vec3d{0.0, 0.0, 0.0};
            for (auto& sp : ms.samples) {
                const f64 s = clampD(d2 != 0.0 ? vdot(vsub(sp.p, c0), dVec) / d2 : 0.0, 0.0, 1.0);
                sp.t = s;
                sp.tangent = dUnit;
            }
        }
    }

    const u32 q = static_cast<u32>(merged.size());
    if (q < 2u || q > 5u) {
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
    buildIn.hasSamples = true;
    buildIn.angleMax = options.preview ? std::max(4, cellAngle) : cellAngle;
    buildIn.probes = 64;
    buildIn.axis = 0u;
    buildIn.maxVertices = 250000u;
    buildIn.preview = options.preview;
    buildIn.edges.resize(q);
    buildIn.samples.resize(q);

    std::vector<u32> vertOrder;
    bool anyPrecLimited = false;
    for (u32 si = 0; si < q; ++si) {
        buildIn.edges[si].cp = merged[si].cp;
        buildIn.samples[si].reserve(merged[si].samples.size());
        for (size_t j = 0; j < merged[si].samples.size(); ++j) {
            const auto& sp = merged[si].samples[j];
            if (sp.precisionLimited) anyPrecLimited = true;
            CellBoundarySampleInput bsi;
            bsi.t = sp.t;
            bsi.position = sp.p;
            bsi.hasTangent = true;
            bsi.exactTangent = sp.tangent;
            bsi.hasKey = true;
            bsi.key = bKeyByVert[merged[si].keys[j]];
            bsi.index = sp.index;
            bsi.stationary = sp.stationary;
            bsi.precisionLimited = sp.precisionLimited;
            buildIn.samples[si].push_back(std::move(bsi));
            if (j + 1 < merged[si].keys.size()) vertOrder.push_back(merged[si].keys[j]);
        }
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
    out.report.angleMax = built.angleMax;
    out.report.probeBudget = 64;
    out.report.probes = 0u;
    out.report.boundaryPrecisionLimited = anyPrecLimited;
    out.report.limited = built.limited;
    out.report.underresolved = false;
    out.report.qualityGuaranteed = false;
    out.report.qualityStage = options.preview ? "preview" : "built";

    computeCrossTangents(&built);
    out.hasEnclosure = built.patch.enclosure(out.enclosureMin, out.enclosureMax);
    return true;
}

bool buildSplineSurfaceFull(const SplineCageData& cage,
                            i32 angle,
                            const cage_resolver::ResolveResult* preResolved,
                            const std::unordered_map<u32, std::vector<EdgeSamplePoint>>* edgeSamples,
                            BuiltSplineSurface& out,
                            std::string* outError) {
    out = {};
    const i32 effAngle = std::max(1, std::min(180, angle > 0 ? angle : (std::isfinite(cage.approxAngle) && cage.approxAngle > 0.0 ? jsRoundPos(cage.approxAngle) : 10)));
    if (preResolved) {
        out.cells = *preResolved;
    } else {
        cage_resolver::ResolveOptions rOpts{};
        if (!cage_resolver::resolveCage(cage, rOpts, out.cells, outError)) return false;
    }
    if (out.cells.fills.empty()) {
        const char* st = out.cells.status == cage_resolver::ResolveStatus::ClosedCandidate ? "closed-candidate"
            : (out.cells.status == cage_resolver::ResolveStatus::SurfaceOpen ? "surface-open" : "unresolved");
        if (outError) *outError = std::string("Surface Builder: cage cells unresolved (") + st + ")";
        return false;
    }

    std::vector<f64> pos64;
    std::vector<u32> idx;
    std::unordered_map<std::string, u32> globalKeyMap;
    out.fillReports.reserve(out.cells.fills.size());

    BuildSplineCellOptions cellOpts{};
    cellOpts.angle = effAngle;
    cellOpts.preview = false;
    cellOpts.edgeSamples = edgeSamples;

    u32 totalLoops = 0u;
    for (const auto& fill : out.cells.fills) {
        totalLoops += static_cast<u32>(fill.loops.size());
        BuiltSplineCell cell;
        if (!buildSplineCell(cage, fill, cellOpts, cell, outError)) return false;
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
        out.fillReports.push_back(std::move(cell.report));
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

    const bool closed = (out.cells.status == cage_resolver::ResolveStatus::ClosedCandidate);
    if (!orientSurfaceF64(pos64.data(), static_cast<u32>(pos64.size() / 3u),
                          idx.data(), static_cast<u32>(idx.size() / 3u),
                          closed, out.meshValidation, nullptr, nullptr, outError)) {
        return false;
    }

    out.positions.resize(pos64.size());
    for (size_t i = 0; i < pos64.size(); ++i) {
        const f32 fv = static_cast<f32>(pos64[i]);
        if (!std::isfinite(fv)) {
            out = {};
            if (outError) *outError = "Surface Builder: vertex coordinates exceed Float32 range";
            return false;
        }
        out.positions[i] = fv;
    }
    out.indices = std::move(idx);
    out.boundarySamples = static_cast<u32>(globalKeyMap.size());
    out.interiorVertices = static_cast<u32>(pos64.size() / 3u) - out.boundarySamples;
    out.triangles = static_cast<u32>(out.indices.size() / 3u);
    out.loops = totalLoops;
    return true;
}

} // namespace frame::surface_builder
