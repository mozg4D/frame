#pragma once

#include "core/types.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <type_traits>
#include <utility>

namespace frame {

constexpr f64 kPiD = 3.1415926535897932384626433832795;
constexpr f32 kPiF = 3.14159265358979323846f;

// Advance the canonical 32-bit LCG (s = s * 1664525 + 1013904223) by composing powers.
inline std::pair<u32, u32> lcg32Jump(u64 draws) {
    u32 a = 1664525u, b = 1013904223u, mul = 1u, add = 0u;
    for (u64 n = draws; n != 0u; n >>= 1u) {
        if (n & 1u) {
            add = a * add + b;
            mul *= a;
        }
        b = a * b + b;
        a *= a;
    }
    return {mul, add};
}

inline u32 lcg32Advance(u32 seed, u64 draws) {
    const auto [mul, add] = lcg32Jump(draws);
    return mul * seed + add;
}

struct Vec2f {
    f32 x = 0.0f, y = 0.0f;
    constexpr Vec2f operator+(Vec2f r) const { return {x + r.x, y + r.y}; }
    constexpr Vec2f operator-(Vec2f r) const { return {x - r.x, y - r.y}; }
    constexpr Vec2f operator*(f32 s) const { return {x * s, y * s}; }
};

struct Vec2d {
    f64 x = 0.0, y = 0.0;
    constexpr Vec2d operator+(Vec2d r) const { return {x + r.x, y + r.y}; }
    constexpr Vec2d operator-(Vec2d r) const { return {x - r.x, y - r.y}; }
    constexpr Vec2d operator-() const { return {-x, -y}; }
    constexpr Vec2d operator*(f64 s) const { return {x * s, y * s}; }
    constexpr Vec2f toFloat() const { return {static_cast<f32>(x), static_cast<f32>(y)}; }
};

inline f64 dot(Vec2d a, Vec2d b) { return a.x * b.x + a.y * b.y; }
inline f64 cross2(Vec2d a, Vec2d b) { return a.x * b.y - a.y * b.x; }
inline f64 length(Vec2d v) { return std::sqrt(dot(v, v)); }

struct Vec3f {
    f32 x = 0.0f, y = 0.0f, z = 0.0f;
    constexpr Vec3f operator+(Vec3f r) const { return {x + r.x, y + r.y, z + r.z}; }
    constexpr Vec3f operator-(Vec3f r) const { return {x - r.x, y - r.y, z - r.z}; }
    constexpr Vec3f operator-() const { return {-x, -y, -z}; }
    constexpr Vec3f operator*(f32 s) const { return {x * s, y * s, z * s}; }
    constexpr Vec3f operator/(f32 s) const { return {x / s, y / s, z / s}; }
};

struct Vec4f {
    f32 x = 0.0f, y = 0.0f, z = 0.0f, w = 0.0f;
};

struct Vec3d {
    f64 x = 0.0, y = 0.0, z = 0.0;
    constexpr Vec3d operator+(Vec3d r) const { return {x + r.x, y + r.y, z + r.z}; }
    constexpr Vec3d operator-(Vec3d r) const { return {x - r.x, y - r.y, z - r.z}; }
    constexpr Vec3d operator-() const { return {-x, -y, -z}; }
    constexpr Vec3d operator*(f64 s) const { return {x * s, y * s, z * s}; }
    constexpr Vec3f toFloat() const { return {static_cast<f32>(x), static_cast<f32>(y), static_cast<f32>(z)}; }
};

inline f32 dot(Vec3f a, Vec3f b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline f64 dot(Vec3d a, Vec3d b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

inline Vec3f cross(Vec3f a, Vec3f b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline Vec3d cross(Vec3d a, Vec3d b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

inline f32 length(Vec3f v) { return std::sqrt(dot(v, v)); }
inline f64 length(Vec3d v) { return std::sqrt(dot(v, v)); }

inline Vec3f normalize(Vec3f v) {
    f32 len = length(v);
    return len > 1e-20f ? (v / len) : Vec3f{0.0f, 1.0f, 0.0f};
}
inline Vec3d normalize(Vec3d v) {
    f64 len = length(v);
    return len > 1e-30 ? (v * (1.0 / len)) : Vec3d{0.0, 1.0, 0.0};
}

// Column-major Float64 4x4 affine matrix (Frame contract: columns 0..3 = X, Y, Z, T; world = parent * local)
struct Mat4d {
    f64 m[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    };

    static Mat4d identity() { return Mat4d{}; }

    static Mat4d translation(Vec3d t) {
        Mat4d r{};
        r.m[12] = t.x;
        r.m[13] = t.y;
        r.m[14] = t.z;
        return r;
    }

    static Mat4d scale(Vec3d s) {
        Mat4d r{};
        r.m[0]  = s.x;
        r.m[5]  = s.y;
        r.m[10] = s.z;
        return r;
    }

    static Mat4d rotationY(f64 rad) {
        Mat4d r{};
        const f64 c = std::cos(rad);
        const f64 s = std::sin(rad);
        r.m[0]  = c;
        r.m[2]  = -s;
        r.m[8]  = s;
        r.m[10] = c;
        return r;
    }

    static Mat4d rotationX(f64 rad) {
        Mat4d r{};
        const f64 c = std::cos(rad);
        const f64 s = std::sin(rad);
        r.m[5]  = c;
        r.m[6]  = s;
        r.m[9]  = -s;
        r.m[10] = c;
        return r;
    }

    static Mat4d rotationZ(f64 rad) {
        Mat4d r{};
        const f64 c = std::cos(rad);
        const f64 s = std::sin(rad);
        r.m[0] = c;
        r.m[1] = s;
        r.m[4] = -s;
        r.m[5] = c;
        return r;
    }

    static Mat4d fromEulerXYZ(Vec3d eulerXYZ) {
        // Canonical Frame Euler order Rx * Ry * Rz matching PWA FM.fromEuler and ClonerPlacements (B-12).
        return mul(mul(rotationX(eulerXYZ.x), rotationY(eulerXYZ.y)), rotationZ(eulerXYZ.z));
    }

    static Mat4d trs(Vec3d t, Vec3d eulerXYZ, Vec3d s) {
        Mat4d r = fromEulerXYZ(eulerXYZ);
        // Scale columns
        r.m[0] *= s.x; r.m[1] *= s.x; r.m[2]  *= s.x;
        r.m[4] *= s.y; r.m[5] *= s.y; r.m[6]  *= s.y;
        r.m[8] *= s.z; r.m[9] *= s.z; r.m[10] *= s.z;
        r.m[12] = t.x; r.m[13] = t.y; r.m[14] = t.z;
        return r;
    }

    // Column-major matrix product C = A * B
    static Mat4d mul(const Mat4d& a, const Mat4d& b) {
        Mat4d out;
        for (int c = 0; c < 4; ++c) {
            const f64 b0 = b.m[c * 4 + 0];
            const f64 b1 = b.m[c * 4 + 1];
            const f64 b2 = b.m[c * 4 + 2];
            const f64 b3 = b.m[c * 4 + 3];
            out.m[c * 4 + 0] = a.m[0] * b0 + a.m[4] * b1 + a.m[8]  * b2 + a.m[12] * b3;
            out.m[c * 4 + 1] = a.m[1] * b0 + a.m[5] * b1 + a.m[9]  * b2 + a.m[13] * b3;
            out.m[c * 4 + 2] = a.m[2] * b0 + a.m[6] * b1 + a.m[10] * b2 + a.m[14] * b3;
            out.m[c * 4 + 3] = a.m[3] * b0 + a.m[7] * b1 + a.m[11] * b2 + a.m[15] * b3;
        }
        return out;
    }

    bool finite() const noexcept {
        for (double x : m) if (!std::isfinite(x)) return false;
        return true;
    }

    // Same column order as the editor and the binary HASH matrix.
    std::array<f64, 12> packedAffine() const {
        return {m[0],m[1],m[2], m[4],m[5],m[6], m[8],m[9],m[10], m[12],m[13],m[14]};
    }
    static Mat4d unpackAffine(const f64* p) {
        return {{p[0],p[1],p[2],0, p[3],p[4],p[5],0, p[6],p[7],p[8],0, p[9],p[10],p[11],1}};
    }

    // Packed 3x4 and full 4x4 affines share the same operation order.
    // The result must not alias either input. The bottom row is implicit.
    template<unsigned Stride>
    static void mulAffineColumns(const f64* a, const f64* b, f64* out) {
        static_assert(Stride == 3 || Stride == 4);
        for (unsigned c = 0; c < 3; ++c) {
            const unsigned i = c * Stride;
            for (unsigned j = 0; j < 3; ++j)
                out[i+j] = a[j]*b[i] + a[Stride+j]*b[i+1] + a[2*Stride+j]*b[i+2];
        }
        constexpr unsigned t = 3 * Stride;
        for (unsigned j = 0; j < 3; ++j)
            out[t+j] = a[j]*b[t] + a[Stride+j]*b[t+1] + a[2*Stride+j]*b[t+2] + a[t+j];
    }
    static Mat4d mulAffine(const Mat4d& a, const Mat4d& b) {
        Mat4d out;
        mulAffineColumns<4>(a.m, b.m, out.m);
        return out;
    }

    Vec3d transformPoint(Vec3d p) const {
        return {
            m[0] * p.x + m[4] * p.y + m[8]  * p.z + m[12],
            m[1] * p.x + m[5] * p.y + m[9]  * p.z + m[13],
            m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]
        };
    }

    Vec3d translationVec() const { return {m[12], m[13], m[14]}; }

    Vec3d transformVector(Vec3d v) const {
        return {
            m[0] * v.x + m[4] * v.y + m[8]  * v.z,
            m[1] * v.x + m[5] * v.y + m[9]  * v.z,
            m[2] * v.x + m[6] * v.y + m[10] * v.z
        };
    }

    Vec3d columnLengths() const {
        const auto norm = [](f64 x, f64 y, f64 z) {
            const f64 squared = x * x + y * y + z * z;
            return std::isnormal(squared) ? std::sqrt(squared) : std::hypot(x, y, z);
        };
        return {norm(m[0], m[1], m[2]), norm(m[4], m[5], m[6]), norm(m[8], m[9], m[10])};
    }

    // Maximum column Euclidean length (conservative upper bound on linear scale)
    f64 maxAxisScale() const {
        const Vec3d s = columnLengths();
        return std::max({s.x, s.y, s.z});
    }

    f64 determinant3x3() const {
        const Vec3d c0{m[0], m[1], m[2]};
        const Vec3d c1{m[4], m[5], m[6]};
        const Vec3d c2{m[8], m[9], m[10]};
        return dot(c0, cross(c1, c2));
    }

    // Exact Float64 axis-angle rotation (Rodrigues)
    static Mat4d rotationAxisAngle(Vec3d axis, f64 rad) {
        const Vec3d u = normalize(axis);
        const f64 c = std::cos(rad);
        const f64 s = std::sin(rad);
        const f64 t = 1.0 - c;
        Mat4d r{};
        r.m[0]  = t * u.x * u.x + c;
        r.m[1]  = t * u.x * u.y + s * u.z;
        r.m[2]  = t * u.x * u.z - s * u.y;
        r.m[4]  = t * u.x * u.y - s * u.z;
        r.m[5]  = t * u.y * u.y + c;
        r.m[6]  = t * u.y * u.z + s * u.x;
        r.m[8]  = t * u.x * u.z + s * u.y;
        r.m[9]  = t * u.y * u.z - s * u.x;
        r.m[10] = t * u.z * u.z + c;
        return r;
    }

    static Mat4d rotationAbout(Vec3d axis, f64 radians, Vec3d pivot) {
        Mat4d result = rotationAxisAngle(axis, radians);
        const Vec3d t = pivot - result.transformVector(pivot);
        result.m[12] = t.x;
        result.m[13] = t.y;
        result.m[14] = t.z;
        return result;
    }

    // Balance both sides before scaling. For A = R B C, each result
    // entry is (B^-1)[i,j] / (C[i] R[j]). Keep powers of two separate so
    // the ratio of two finite axes need not itself fit in a double.
    static bool balancedLinearInverse(const Mat4d& a, Mat4d& inv) {
        int cols[3], rows[3];
        for (int j = 0; j < 3; ++j) {
            const auto* p = a.m + 4*j;
            const f64 scale = std::max({std::abs(p[0]), std::abs(p[1]), std::abs(p[2])});
            if (!(scale > 0) || !std::isfinite(scale)) return false;
            cols[j] = std::ilogb(scale);
        }
        Mat4d b;
        for (int i = 0; i < 3; ++i) {
            int e = std::numeric_limits<int>::min();
            for (int j = 0; j < 3; ++j) {
                const auto v = a.m[4*j+i];
                if (!std::isfinite(v)) return false;
                if (v) e = std::max(e, std::ilogb(v) - cols[j]);
            }
            if (e == std::numeric_limits<int>::min()) return false;
            rows[i] = e;
            for (int j = 0; j < 3; ++j) b.m[4*j+i] = std::scalbn(a.m[4*j+i], -e - cols[j]);
        }
        const Vec3d x{b.m[0], b.m[1], b.m[2]}, y{b.m[4], b.m[5], b.m[6]}, z{b.m[8], b.m[9], b.m[10]};
        const Vec3d adj[]{cross(y, z), cross(z, x), cross(x, y)};
        const f64 det = dot(x, adj[0]);
        if (!det) return false;
        int exponent;
        const auto factor = std::frexp(det, &exponent);
        for (int i = 0; i < 3; ++i) {
            const auto v = adj[i];
            if (!v.x && !v.y && !v.z) return false;
            inv.m[i]   = std::scalbn(v.x / factor, -cols[i] - rows[0] - exponent);
            inv.m[i+4] = std::scalbn(v.y / factor, -cols[i] - rows[1] - exponent);
            inv.m[i+8] = std::scalbn(v.z / factor, -cols[i] - rows[2] - exponent);
        }
        return true;
    }

    // Same order as the original browser inverse for ordinary transforms.
    static bool tryInverseAffine(const Mat4d& a, Mat4d& result) {
        const Vec3d c0{a.m[0], a.m[1], a.m[2]};
        const Vec3d c1{a.m[4], a.m[5], a.m[6]};
        const Vec3d c2{a.m[8], a.m[9], a.m[10]};
        const f64 maxAbs = std::max({std::abs(c0.x), std::abs(c0.y), std::abs(c0.z),
                                     std::abs(c1.x), std::abs(c1.y), std::abs(c1.z),
                                     std::abs(c2.x), std::abs(c2.y), std::abs(c2.z)});
        if (!(maxAbs > 0.0) || !std::isfinite(maxAbs)) return false;
        const f64 invS = 1.0 / maxAbs;
        const Vec3d s0 = c0 * invS;
        const Vec3d s1 = c1 * invS;
        const Vec3d s2 = c2 * invS;
        const Vec3d r0 = cross(s1, s2);
        const Vec3d r1 = cross(s2, s0);
        const Vec3d r2 = cross(s0, s1);
        const f64 det = dot(s0, r0);
        Mat4d inv{};
        const f64 invDet = det ? invS / det : 0.;
        // Roundoff only selects a more accurate calculation. It is not a rejection threshold.
        if (std::abs(det) > 16 * std::numeric_limits<f64>::epsilon() && std::isnormal(invDet)) {
            inv.m[0] = r0.x * invDet; inv.m[4] = r0.y * invDet; inv.m[8]  = r0.z * invDet;
            inv.m[1] = r1.x * invDet; inv.m[5] = r1.y * invDet; inv.m[9]  = r1.z * invDet;
            inv.m[2] = r2.x * invDet; inv.m[6] = r2.y * invDet; inv.m[10] = r2.z * invDet;
        } else if (!balancedLinearInverse(a, inv)) return false;
        for (int j = 0; j < 3; ++j)
            for (int i = 0; i < 3; ++i)
                if (!std::isfinite(inv.m[4 * j + i])) return false;
        const Vec3d t = a.translationVec();
        const Vec3d invT = inv.transformVector({-t.x, -t.y, -t.z});
        if (!std::isfinite(invT.x) || !std::isfinite(invT.y) || !std::isfinite(invT.z)) return false;
        inv.m[12] = invT.x;
        inv.m[13] = invT.y;
        inv.m[14] = invT.z;
        result = inv;
        return true;
    }
    bool invertible() const {
        Mat4d unused;
        return tryInverseAffine(*this, unused);
    }

    static Mat4d inverseAffine(const Mat4d& a) {
        Mat4d result{};
        tryInverseAffine(a, result);
        return result;
    }

    // Cancellation-free stretch of affine frame `m` by `factor` along unit `axisDir` about `pivot`.
    // Avoids O(1) - O(1) precision loss when scaling rotated frames down near zero and back.
    static Mat4d applyStretchAbout(const Mat4d& m, Vec3d axisDir, f64 factor, Vec3d pivot) {
        if (!std::isfinite(factor) || !std::isfinite(axisDir.x) || !std::isfinite(axisDir.y) || !std::isfinite(axisDir.z)) {
            return m;
        }
        // Scale-normalize axisDir so extreme magnitudes (1e-160..1e200) never underflow or overflow (B-16).
        const f64 maxAxis = std::max({std::abs(axisDir.x), std::abs(axisDir.y), std::abs(axisDir.z)});
        if (!(maxAxis > 0.0)) return m;
        const Vec3d sa = axisDir * (1.0 / maxAxis);
        const f64 saLen = std::sqrt(sa.x * sa.x + sa.y * sa.y + sa.z * sa.z);
        if (!(saLen > 0.0) || !std::isfinite(saLen)) return m;
        const Vec3d u = sa * (1.0 / saLen);
        Mat4d out = m;
        for (int j = 0; j < 3; ++j) {
            const Vec3d c{m.m[j * 4], m.m[j * 4 + 1], m.m[j * 4 + 2]};
            const f64 maxC = std::max({std::abs(c.x), std::abs(c.y), std::abs(c.z)});
            if (!(maxC > 0.0) || !std::isfinite(maxC)) continue;
            const Vec3d sc = c * (1.0 / maxC);
            const f64 sLen = std::sqrt(sc.x * sc.x + sc.y * sc.y + sc.z * sc.z);
            const f64 sProj = dot(sc, u);
            const Vec3d sPerp = sc - u * sProj;
            const f64 sPerpLen = std::sqrt(sPerp.x * sPerp.x + sPerp.y * sPerp.y + sPerp.z * sPerp.z);
            Vec3d nc = c;
            if (sPerpLen <= sLen * 1e-13) {
                nc = c * factor;
            } else if (std::abs(sProj) <= sLen * 1e-13) {
                nc = c;
            } else if (maxC > 1e150 || maxC < 1e-150) {
                if (maxC < 1e-150 && std::abs(factor) > 1e150) {
                    nc = sPerp * maxC + u * ((factor * maxC) * sProj);
                } else {
                    nc = (sPerp + u * (factor * sProj)) * maxC;
                }
            } else {
                const f64 proj = dot(c, u);
                const Vec3d perp = c - u * proj;
                nc = perp + u * (factor * proj);
            }
            out.m[j * 4]     = nc.x;
            out.m[j * 4 + 1] = nc.y;
            out.m[j * 4 + 2] = nc.z;
        }
        const Vec3d dp = m.translationVec() - pivot;
        const Vec3d nt = pivot + dp + u * ((factor - 1.0) * dot(dp, u));
        out.m[12] = nt.x;
        out.m[13] = nt.y;
        out.m[14] = nt.z;
        return out;
    }

    static Mat4d applyUniformScaleAbout(const Mat4d& m, f64 factor, Vec3d pivot) {
        if (!std::isfinite(factor)) return m;
        Mat4d out = m;
        for (int j = 0; j < 3; ++j) {
            out.m[j * 4]     = m.m[j * 4] * factor;
            out.m[j * 4 + 1] = m.m[j * 4 + 1] * factor;
            out.m[j * 4 + 2] = m.m[j * 4 + 2] * factor;
        }
        const Vec3d nt = pivot + (m.translationVec() - pivot) * factor;
        out.m[12] = nt.x;
        out.m[13] = nt.y;
        out.m[14] = nt.z;
        return out;
    }

    // Higham iterative Float64 polar decomposition of upper-left 3x3 -> pure right-handed orthonormal rotation Q
    // (Frame contract: balanced 3x3 inversion + overflow-safe Frobenius gain without arbitrary det cutoffs!)
    static Mat4d polarDecomposeBasis(const Mat4d& a) {
        f64 q[9] = {
            a.m[0], a.m[1], a.m[2],
            a.m[4], a.m[5], a.m[6],
            a.m[8], a.m[9], a.m[10]
        };
        f64 err = 1e30;
        for (int iter = 0; iter < 40; ++iter) {
            f64 maxAbs = 0.0;
            for (f64 v : q) maxAbs = std::max(maxAbs, std::abs(v));
            if (!(maxAbs > 0.0) || !std::isfinite(maxAbs)) break;
            const f64 invMax = 1.0 / maxAbs;
            for (f64& v : q) v *= invMax;

            Mat4d qm{};
            qm.m[0] = q[0]; qm.m[1] = q[1]; qm.m[2]  = q[2];
            qm.m[4] = q[3]; qm.m[5] = q[4]; qm.m[6]  = q[5];
            qm.m[8] = q[6]; qm.m[9] = q[7]; qm.m[10] = q[8];
            Mat4d invQ{};
            if (!tryInverseAffine(qm, invQ)) break;
            const f64 invT[9] = {
                invQ.m[0], invQ.m[4], invQ.m[8],
                invQ.m[1], invQ.m[5], invQ.m[9],
                invQ.m[2], invQ.m[6], invQ.m[10]
            };
            f64 maxI = 0.0;
            for (f64 v : invT) maxI = std::max(maxI, std::abs(v));
            if (!(maxI > 0.0) || !std::isfinite(maxI)) break;
            f64 normQ2 = 0.0, normIScaled2 = 0.0;
            const f64 invMaxI = 1.0 / maxI;
            for (int i = 0; i < 9; ++i) {
                normQ2 += q[i] * q[i];
                const f64 s = invT[i] * invMaxI;
                normIScaled2 += s * s;
            }
            const f64 normQ = std::sqrt(normQ2);
            const f64 normIScaled = std::sqrt(normIScaled2);
            if (!(normQ > 0.0) || !(normIScaled > 0.0)) break;
            const f64 sqrtMaxI = std::sqrt(maxI);
            const f64 sqrtRatio = std::sqrt(normIScaled / normQ);
            const f64 gain = sqrtMaxI * sqrtRatio;
            const f64 scaledInvGain = sqrtMaxI / sqrtRatio;
            if (!(gain > 0.0) || !std::isfinite(gain) || !std::isfinite(scaledInvGain)) break;
            for (int i = 0; i < 9; ++i) {
                q[i] = 0.5 * (gain * q[i] + (invT[i] * invMaxI) * scaledInvGain);
            }
            err = 0.0;
            for (int i = 0; i < 3; ++i) {
                for (int j = 0; j < 3; ++j) {
                    const f64 d = q[i * 3] * q[j * 3] + q[i * 3 + 1] * q[j * 3 + 1] + q[i * 3 + 2] * q[j * 3 + 2];
                    err = std::max(err, std::abs(d - (i == j ? 1.0 : 0.0)));
                }
            }
            if (err < 1e-15) break;
        }
        if (!std::isfinite(err) || err > 1e-9) return identity();
        Vec3d x = normalize(Vec3d{q[0], q[1], q[2]});
        Vec3d y = normalize(Vec3d{q[3], q[4], q[5]} - x * dot(Vec3d{q[3], q[4], q[5]}, x));
        Vec3d z = normalize(Vec3d{q[6], q[7], q[8]} - x * dot(Vec3d{q[6], q[7], q[8]}, x) - y * dot(Vec3d{q[6], q[7], q[8]}, y));
        if (dot(x, cross(y, z)) < 0.0) {
            x = -x;
        }
        Mat4d out{};
        out.m[0] = x.x; out.m[1] = x.y; out.m[2]  = x.z;
        out.m[4] = y.x; out.m[5] = y.y; out.m[6]  = y.z;
        out.m[8] = z.x; out.m[9] = z.y; out.m[10] = z.z;
        return out;
    }

    // Translation-preserving polar-decomposed rigid frame (matching PWA FM.rigid).
    static Mat4d rigidFrame(const Mat4d& a) {
        Mat4d out = polarDecomposeBasis(a);
        out.m[12] = a.m[12];
        out.m[13] = a.m[13];
        out.m[14] = a.m[14];
        return out;
    }

    // Extracts XYZ Euler angles (radians) from polar-decomposed orthonormal rotation matching Mat4d::trs (Rx * Ry * Rz, B-12)
    static Vec3d extractEulerXYZ(const Mat4d& a) {
        const Mat4d r = polarDecomposeBasis(a);
        // R = Rx * Ry * Rz => r.m[8] = sin(ry), r.m[0] = cos(ry)cos(rz), r.m[4] = -cos(ry)sin(rz),
        // r.m[9] = -sin(rx)cos(ry), r.m[10] = cos(rx)cos(ry); gimbal lock (cos(ry) ~ 0, rz = 0):
        // r.m[5] = cos(rx), r.m[6] = sin(rx).
        const f64 sy = std::clamp(r.m[8], -1.0, 1.0);
        const f64 ry = std::asin(sy);
        f64 rx = 0.0, rz = 0.0;
        if (std::hypot(r.m[0], r.m[4]) > 1e-6) {
            rx = std::atan2(-r.m[9], r.m[10]);
            rz = std::atan2(-r.m[4], r.m[0]);
        } else {
            rx = std::atan2(r.m[6], r.m[5]);
            rz = 0.0;
        }
        const auto clean = [](f64 v) { return std::abs(v) < 1e-12 ? 0.0 : v; };
        return {clean(rx), clean(ry), clean(rz)};
    }
};

// Compact 48-byte row-packed 3x4 affine transform for GPU (Camera-Relative Floating Origin!)
// Each row is a float4: row0 = (Xx, Yx, Zx, Tx), row1 = (Xy, Yy, Zy, Ty), row2 = (Xz, Yz, Zz, Tz)
// Applying to point p: (dot(row0.xyz, p) + row0.w, dot(row1.xyz, p) + row1.w, dot(row2.xyz, p) + row2.w)
struct Float3x4 {
    Vec4f r0{1, 0, 0, 0};
    Vec4f r1{0, 1, 0, 0};
    Vec4f r2{0, 0, 1, 0};

    static Float3x4 fromWorldCameraRelative(const Mat4d& world, Vec3d cameraOrigin) {
        Float3x4 out;
        out.r0 = {
            static_cast<f32>(world.m[0]),
            static_cast<f32>(world.m[4]),
            static_cast<f32>(world.m[8]),
            static_cast<f32>(world.m[12] - cameraOrigin.x)
        };
        out.r1 = {
            static_cast<f32>(world.m[1]),
            static_cast<f32>(world.m[5]),
            static_cast<f32>(world.m[9]),
            static_cast<f32>(world.m[13] - cameraOrigin.y)
        };
        out.r2 = {
            static_cast<f32>(world.m[2]),
            static_cast<f32>(world.m[6]),
            static_cast<f32>(world.m[10]),
            static_cast<f32>(world.m[14] - cameraOrigin.z)
        };
        return out;
    }
};
static_assert(sizeof(Float3x4) == 48);

// Column-major Float32 4x4 matrix (matches Slang -matrix-layout-column-major)
struct Mat4f {
    f32 m[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    };

    static Mat4f identity() { return Mat4f{}; }

    static Mat4f mul(const Mat4f& a, const Mat4f& b) {
        Mat4f out;
        for (int c = 0; c < 4; ++c) {
            const f32 b0 = b.m[c * 4 + 0];
            const f32 b1 = b.m[c * 4 + 1];
            const f32 b2 = b.m[c * 4 + 2];
            const f32 b3 = b.m[c * 4 + 3];
            out.m[c * 4 + 0] = a.m[0] * b0 + a.m[4] * b1 + a.m[8]  * b2 + a.m[12] * b3;
            out.m[c * 4 + 1] = a.m[1] * b0 + a.m[5] * b1 + a.m[9]  * b2 + a.m[13] * b3;
            out.m[c * 4 + 2] = a.m[2] * b0 + a.m[6] * b1 + a.m[10] * b2 + a.m[14] * b3;
            out.m[c * 4 + 3] = a.m[3] * b0 + a.m[7] * b1 + a.m[11] * b2 + a.m[15] * b3;
        }
        return out;
    }

    // Right-handed Infinite Reverse-Z Perspective (DX12 NDC z in [0, 1]: near -> 1.0, inf -> 0.0)
    // View space looks down -Z, +X right, +Y up.
    static Mat4f perspectiveReverseZInfinite(f64 fovYRad, f32 aspect, f32 nearPlane) {
        const f32 f = static_cast<f32>(1.0 / std::tan(fovYRad * 0.5));
        Mat4f p{};
        for (f32& v : p.m) v = 0.0f;
        p.m[0]  = f / std::max(aspect, std::numeric_limits<f32>::min());
        p.m[5]  = f;
        p.m[10] = 0.0f;
        p.m[11] = -1.0f;      // w_clip = -z_view
        p.m[14] = nearPlane;  // z_clip = nearPlane -> z_ndc = nearPlane / (-z_view) = 1 at z_view = -near, 0 at inf
        return p;
    }

    // Right-handed Orthographic Reverse-Z (DX12 NDC z in [0, 1]: z_view = -nearPlane -> 1.0, -farPlane -> 0.0)
    static Mat4f orthoReverseZ(f32 halfWidth, f32 halfHeight, f32 nearPlane, f32 farPlane) {
        // Keep a positive normal reciprocal on the GPU at any scene scale.
        constexpr f32 minimum = std::numeric_limits<f32>::min();
        const f32 hw = std::max(halfWidth, minimum);
        const f32 hh = std::max(halfHeight, minimum);
        const f32 span = farPlane - nearPlane;
        if (!(span >= minimum) || !std::isfinite(span)) return {};
        Mat4f p{};
        for (f32& v : p.m) v = 0.0f;
        p.m[0]  = 1.0f / hw;
        p.m[5]  = 1.0f / hh;
        p.m[10] = 1.0f / span;
        p.m[14] = farPlane / span;
        p.m[15] = 1.0f;
        return p;
    }

    // Right-handed rotation-only View matrix (camera at Floating Origin (0,0,0)!)
    static Mat4f lookBasis(Vec3f right, Vec3f up, Vec3f forward) {
        // Forward points into the scene (-Z in view space)
        Mat4f v{};
        v.m[0] = right.x;    v.m[4] = right.y;    v.m[8]  = right.z;    v.m[12] = 0.0f;
        v.m[1] = up.x;       v.m[5] = up.y;       v.m[9]  = up.z;       v.m[13] = 0.0f;
        v.m[2] = -forward.x; v.m[6] = -forward.y; v.m[10] = -forward.z; v.m[14] = 0.0f;
        v.m[3] = 0.0f;       v.m[7] = 0.0f;       v.m[11] = 0.0f;       v.m[15] = 1.0f;
        return v;
    }

    Vec4f mulVec4(Vec4f v) const {
        return {
            m[0] * v.x + m[4] * v.y + m[8]  * v.z + m[12] * v.w,
            m[1] * v.x + m[5] * v.y + m[9]  * v.z + m[13] * v.w,
            m[2] * v.x + m[6] * v.y + m[10] * v.z + m[14] * v.w,
            m[3] * v.x + m[7] * v.y + m[11] * v.z + m[15] * v.w
        };
    }

    static Mat4f inverse(const Mat4f& src) {
        // Cofactors contain products of three projection terms. Evaluate in
        // double so a valid narrow or wide orthographic view stays invertible.
        f64 m[16], inv[16];
        for (int i = 0; i < 16; ++i) m[i] = src.m[i];
        inv[0]  =  m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
        inv[4]  = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
        inv[8]  =  m[4]*m[9]*m[15]  - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
        inv[12] = -m[4]*m[9]*m[14]  + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];

        inv[1]  = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
        inv[5]  =  m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
        inv[9]  = -m[0]*m[9]*m[15]  + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
        inv[13] =  m[0]*m[9]*m[14]  - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];

        inv[2]  =  m[1]*m[6]*m[15]  - m[1]*m[7]*m[14]  - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7]  - m[13]*m[3]*m[6];
        inv[6]  = -m[0]*m[6]*m[15]  + m[0]*m[7]*m[14]  + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7]  + m[12]*m[3]*m[6];
        inv[10] =  m[0]*m[5]*m[15]  - m[0]*m[7]*m[13]  - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7]  - m[12]*m[3]*m[5];
        inv[14] = -m[0]*m[5]*m[14]  + m[0]*m[6]*m[13]  + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6]  + m[12]*m[2]*m[5];

        inv[3]  = -m[1]*m[6]*m[11]  + m[1]*m[7]*m[10]  + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7]   + m[9]*m[3]*m[6];
        inv[7]  =  m[0]*m[6]*m[11]  - m[0]*m[7]*m[10]  - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7]   - m[8]*m[3]*m[6];
        inv[11] = -m[0]*m[5]*m[11]  + m[0]*m[7]*m[9]   + m[4]*m[1]*m[11] - m[4]*m[3]*m[9]  - m[8]*m[1]*m[7]   + m[8]*m[3]*m[5];
        inv[15] =  m[0]*m[5]*m[10]  - m[0]*m[6]*m[9]   - m[4]*m[1]*m[10] + m[4]*m[2]*m[9]  + m[8]*m[1]*m[6]   - m[8]*m[2]*m[5];

        f64 det = 0, magnitude = 0;
        for (int i = 0; i < 4; ++i) {
            const f64 term = m[i] * inv[4*i];
            det += term;
            magnitude += std::abs(term);
        }
        if (!(std::abs(det) > 16 * std::numeric_limits<f64>::epsilon() * magnitude)) return {};
        const f64 invDet = 1.0 / det;
        Mat4f out{};
        for (int i = 0; i < 16; ++i) {
            const f64 v = inv[i] * invDet;
            if (!(std::abs(v) <= std::numeric_limits<f32>::max())) return {};
            out.m[i] = static_cast<f32>(v);
        }
        return out;
    }
};
static_assert(sizeof(Mat4f) == 64);

struct Aabb3f {
    Vec3f min{+std::numeric_limits<f32>::max(), +std::numeric_limits<f32>::max(), +std::numeric_limits<f32>::max()};
    Vec3f max{-std::numeric_limits<f32>::max(), -std::numeric_limits<f32>::max(), -std::numeric_limits<f32>::max()};

    void expand(Vec3f p) {
        min.x = std::min(min.x, p.x); min.y = std::min(min.y, p.y); min.z = std::min(min.z, p.z);
        max.x = std::max(max.x, p.x); max.y = std::max(max.y, p.y); max.z = std::max(max.z, p.z);
    }

    Vec3f center() const { return (min + max) * 0.5f; }
    f32 radius() const { return length((max - min) * 0.5f); }
};

struct BoundingSphere4f {
    f32 x = 0.0f, y = 0.0f, z = 0.0f, r = 0.0f;
};
static_assert(sizeof(BoundingSphere4f) == 16);

// Packed octahedral normal (16-bit signed X + 16-bit signed Y) -> high precision in 4 bytes
inline u32 packOctNormal(Vec3f n) {
    n = normalize(n);
    const f32 invL1 = 1.0f / (std::abs(n.x) + std::abs(n.y) + std::abs(n.z) + 1e-20f);
    f32 ox = n.x * invL1;
    f32 oy = n.y * invL1;
    if (n.z < 0.0f) {
        const f32 nx = (1.0f - std::abs(oy)) * (ox >= 0.0f ? 1.0f : -1.0f);
        const f32 ny = (1.0f - std::abs(ox)) * (oy >= 0.0f ? 1.0f : -1.0f);
        ox = nx;
        oy = ny;
    }
    const i16 ix = static_cast<i16>(std::clamp(std::lround(ox * 32767.0f), -32767l, 32767l));
    const i16 iy = static_cast<i16>(std::clamp(std::lround(oy * 32767.0f), -32767l, 32767l));
    return static_cast<u32>(static_cast<u16>(ix)) | (static_cast<u32>(static_cast<u16>(iy)) << 16);
}

template<typename Vector>
inline Vector unpackOctVector(u32 packed) {
    using Scalar = decltype(Vector::x);
    const auto lane = [](u32 bits) {
        const auto value = static_cast<Scalar>(static_cast<i16>(bits & 0xffffu)) / Scalar(32767);
        if constexpr (std::is_same_v<Vector, Vec3d>) return std::max(Scalar(-1), value);
        return value;
    };
    Vector n{lane(packed), lane(packed >> 16), 0};
    n.z = 1 - std::abs(n.x) - std::abs(n.y);
    if (n.z < 0) {
        const Scalar nx = (1 - std::abs(n.y)) * (n.x >= 0 ? 1 : -1);
        n.y = (1 - std::abs(n.x)) * (n.y >= 0 ? 1 : -1);
        n.x = nx;
    }
    return normalize(n);
}

inline Vec3f unpackOctNormal(u32 packed) { return unpackOctVector<Vec3f>(packed); }

constexpr u32 packRgba8(u8 r, u8 g, u8 b, u8 a = 255) {
    return static_cast<u32>(r) | (static_cast<u32>(g) << 8) | (static_cast<u32>(b) << 16) | (static_cast<u32>(a) << 24);
}

inline u32 packRgba8Float(f32 r, f32 g, f32 b, f32 a = 1.0f) {
    auto c = [](f32 v) -> u8 { return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    return packRgba8(c(r), c(g), c(b), c(a));
}

} // namespace frame
