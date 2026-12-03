#pragma once

#include "core/types.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace frame {

constexpr f64 kPiD = 3.1415926535897932384626433832795;
constexpr f32 kPiF = 3.14159265358979323846f;

struct Vec2f {
    f32 x = 0.0f, y = 0.0f;
    constexpr Vec2f operator+(Vec2f r) const { return {x + r.x, y + r.y}; }
    constexpr Vec2f operator-(Vec2f r) const { return {x - r.x, y - r.y}; }
    constexpr Vec2f operator*(f32 s) const { return {x * s, y * s}; }
};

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

    static Mat4d trs(Vec3d t, Vec3d eulerXYZ, Vec3d s) {
        Mat4d r = mul(mul(rotationZ(eulerXYZ.z), rotationY(eulerXYZ.y)), rotationX(eulerXYZ.x));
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

    // Fast affine multiplication assuming bottom row [0,0,0,1]
    static Mat4d mulAffine(const Mat4d& a, const Mat4d& b) {
        Mat4d out;
        for (int c = 0; c < 3; ++c) {
            const f64 b0 = b.m[c * 4 + 0];
            const f64 b1 = b.m[c * 4 + 1];
            const f64 b2 = b.m[c * 4 + 2];
            out.m[c * 4 + 0] = a.m[0] * b0 + a.m[4] * b1 + a.m[8]  * b2;
            out.m[c * 4 + 1] = a.m[1] * b0 + a.m[5] * b1 + a.m[9]  * b2;
            out.m[c * 4 + 2] = a.m[2] * b0 + a.m[6] * b1 + a.m[10] * b2;
            out.m[c * 4 + 3] = 0.0;
        }
        const f64 tx = b.m[12], ty = b.m[13], tz = b.m[14];
        out.m[12] = a.m[0] * tx + a.m[4] * ty + a.m[8]  * tz + a.m[12];
        out.m[13] = a.m[1] * tx + a.m[5] * ty + a.m[9]  * tz + a.m[13];
        out.m[14] = a.m[2] * tx + a.m[6] * ty + a.m[10] * tz + a.m[14];
        out.m[15] = 1.0;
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

    // Maximum column Euclidean length (conservative upper bound on linear scale)
    f64 maxAxisScale() const {
        const f64 sx = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
        const f64 sy = std::sqrt(m[4] * m[4] + m[5] * m[5] + m[6] * m[6]);
        const f64 sz = std::sqrt(m[8] * m[8] + m[9] * m[9] + m[10] * m[10]);
        return std::max({sx, sy, sz});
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
    static Mat4f perspectiveReverseZInfinite(f32 fovYRad, f32 aspect, f32 nearPlane) {
        const f32 f = 1.0f / std::tan(fovYRad * 0.5f);
        Mat4f p{};
        for (f32& v : p.m) v = 0.0f;
        p.m[0]  = f / std::max(aspect, 1e-4f);
        p.m[5]  = f;
        p.m[10] = 0.0f;
        p.m[11] = -1.0f;      // w_clip = -z_view
        p.m[14] = nearPlane;  // z_clip = nearPlane -> z_ndc = nearPlane / (-z_view) = 1 at z_view = -near, 0 at inf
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
        const f32* m = src.m;
        f32 inv[16];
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

        f32 det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
        Mat4f out{};
        if (std::abs(det) < 1e-20f) return out;
        f32 invDet = 1.0f / det;
        for (int i = 0; i < 16; ++i) out.m[i] = inv[i] * invDet;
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

inline Vec3f unpackOctNormal(u32 packed) {
    const f32 ox = static_cast<f32>(static_cast<i16>(packed & 0xFFFFu)) / 32767.0f;
    const f32 oy = static_cast<f32>(static_cast<i16>((packed >> 16) & 0xFFFFu)) / 32767.0f;
    Vec3f n{ox, oy, 1.0f - std::abs(ox) - std::abs(oy)};
    if (n.z < 0.0f) {
        const f32 nx = (1.0f - std::abs(n.y)) * (n.x >= 0.0f ? 1.0f : -1.0f);
        const f32 ny = (1.0f - std::abs(n.x)) * (n.y >= 0.0f ? 1.0f : -1.0f);
        n.x = nx;
        n.y = ny;
    }
    return normalize(n);
}

constexpr u32 packRgba8(u8 r, u8 g, u8 b, u8 a = 255) {
    return static_cast<u32>(r) | (static_cast<u32>(g) << 8) | (static_cast<u32>(b) << 16) | (static_cast<u32>(a) << 24);
}

inline u32 packRgba8Float(f32 r, f32 g, f32 b, f32 a = 1.0f) {
    auto c = [](f32 v) -> u8 { return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    return packRgba8(c(r), c(g), c(b), c(a));
}

} // namespace frame
