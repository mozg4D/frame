#include "geometry/spline_patch.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>
#include <unordered_set>

namespace frame {

namespace {

constexpr const char* kShapeNames[static_cast<size_t>(SplineShapeType::Count)] = {
    "spline", "square", "circle", "polyhedron", "text", "helix", "gear", "pulley",
    "spline_patch", "extrude", "sweep", "lathe", "boolean",
    "cube", "cylinder", "tube", "sphere", "capsule", "nut", "washer", "bolt",
    "render", "instance", "cloner", "symmetry", "target", "unite"
};

struct ByteReader {
    const u8* data = nullptr;
    size_t    size = 0;
    size_t    at   = 0;

    bool need(size_t n) const { return at + n <= size; }
    bool readU8(u8& v) {
        if (!need(1)) return false;
        v = data[at++];
        return true;
    }
    bool readU16(u16& v) {
        if (!need(2)) return false;
        std::memcpy(&v, data + at, 2);
        at += 2;
        return true;
    }
    bool readU32(u32& v) {
        if (!need(4)) return false;
        std::memcpy(&v, data + at, 4);
        at += 4;
        return true;
    }
    bool readF64(f64& v) {
        if (!need(8)) return false;
        std::memcpy(&v, data + at, 8);
        at += 8;
        return std::isfinite(v);
    }
    bool readBool(bool& v) {
        u8 b = 0;
        if (!readU8(b) || b > 1) return false;
        v = b != 0;
        return true;
    }
    bool readString(std::string& s) {
        u16 len = 0;
        if (!readU16(len) || !need(len)) return false;
        s.assign(reinterpret_cast<const char*>(data + at), len);
        at += len;
        return true;
    }
    bool readVec3d(Vec3d& p) {
        return readF64(p.x) && readF64(p.y) && readF64(p.z);
    }
};

struct ByteWriter {
    std::vector<u8>& out;

    void writeU8(u8 v) { out.push_back(v); }
    void writeU16(u16 v) {
        const size_t pos = out.size();
        out.resize(pos + 2);
        std::memcpy(out.data() + pos, &v, 2);
    }
    void writeU32(u32 v) {
        const size_t pos = out.size();
        out.resize(pos + 4);
        std::memcpy(out.data() + pos, &v, 4);
    }
    void writeF64(f64 v) {
        const size_t pos = out.size();
        out.resize(pos + 8);
        std::memcpy(out.data() + pos, &v, 8);
    }
    bool writeString(std::string_view s) {
        if (s.size() > 65535u) return false;
        writeU16(static_cast<u16>(s.size()));
        out.insert(out.end(), reinterpret_cast<const u8*>(s.data()),
                   reinterpret_cast<const u8*>(s.data()) + s.size());
        return true;
    }
    bool writeVec3d(Vec3d p) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
        writeF64(p.x);
        writeF64(p.y);
        writeF64(p.z);
        return true;
    }
};

// ============================================================================
// Exact Fast-Patch Gregory Surface Math (1:1 port of index.html frame-fast-patch-wgsl)
// ============================================================================

inline Vec3f safeUnit(Vec3f v) {
    const f32 l2 = dot(v, v);
    return l2 > 1e-24f ? (v * (1.0f / std::sqrt(l2))) : Vec3f{0.0f, 0.0f, 0.0f};
}

inline Vec3f safeNorm(Vec3f v) {
    const f32 l2 = dot(v, v);
    return l2 > 1e-24f ? (v * (1.0f / std::sqrt(l2))) : Vec3f{0.0f, 1.0f, 0.0f};
}

inline Vec3f mix3(Vec3f a, Vec3f b, f32 t) {
    return a * (1.0f - t) + b * t;
}

inline Vec3f bezEval(Vec3f p0, Vec3f p1, Vec3f p2, Vec3f p3, f32 t) {
    const f32 s = 1.0f - t;
    return p0 * (s * s * s) + p1 * (3.0f * s * s * t) + p2 * (3.0f * s * t * t) + p3 * (t * t * t);
}

inline Vec3f bezDeriv(Vec3f p0, Vec3f p1, Vec3f p2, Vec3f p3, f32 t) {
    const f32 s = 1.0f - t;
    return (p1 - p0) * (3.0f * s * s) + (p2 - p1) * (6.0f * s * t) + (p3 - p2) * (3.0f * t * t);
}

inline Vec3f hermiteEval(Vec3f A, Vec3f B, Vec3f dA, Vec3f dB, f32 s) {
    const f32 s2 = s * s;
    const f32 s3 = s2 * s;
    return A * (2.0f * s3 - 3.0f * s2 + 1.0f) + dA * (s3 - 2.0f * s2 + s)
         + B * (-2.0f * s3 + 3.0f * s2) + dB * (s3 - s2);
}

inline f32 idealSpeed(Vec3f chord, Vec3f dir) {
    const f32 L = length(chord);
    if (L < 1e-12f) return 0.0f;
    const f32 dp = std::clamp(dot(dir, chord) / L, 0.0f, 1.0f);
    return (2.0f * L) / (1.0f + dp);
}

inline Vec3f lagrange5(Vec3f P0, Vec3f P1, Vec3f P2, Vec3f P3, Vec3f P4, f32 s) {
    const f32 x  = 4.0f * s;
    const f32 w0 = (x - 1.0f) * (x - 2.0f) * (x - 3.0f) * (x - 4.0f) * (1.0f / 24.0f);
    const f32 w1 = -x * (x - 2.0f) * (x - 3.0f) * (x - 4.0f) * (1.0f / 6.0f);
    const f32 w2 = x * (x - 1.0f) * (x - 3.0f) * (x - 4.0f) * 0.25f;
    const f32 w3 = -x * (x - 1.0f) * (x - 2.0f) * (x - 4.0f) * (1.0f / 6.0f);
    const f32 w4 = x * (x - 1.0f) * (x - 2.0f) * (x - 3.0f) * (1.0f / 24.0f);
    return P0 * w0 + P1 * w1 + P2 * w2 + P3 * w3 + P4 * w4;
}

constexpr f32 kPentVX[5] = {0.0f, 0.951056516f, 0.587785252f, -0.587785252f, -0.951056516f};
constexpr f32 kPentVY[5] = {-1.0f, -0.309016994f, 0.809016994f, 0.809016994f, -0.309016994f};

struct SurfSample {
    Vec3f pos{};
    Vec3f norm{0.0f, 1.0f, 0.0f};
};

struct CellPacket {
    u32 sides = 0;
    f32 flipSign = 1.0f;
    std::array<Vec3f, 15> P{};  // Boundary cubic CPs (3 * k + {0,1,2})
    std::array<Vec3f, 10> cd{}; // Cross-derivative CPs (2 * k + {0,1})
    Vec3f flatNormal{0.0f, 1.0f, 0.0f};
};

std::array<Vec3f, 4> loadNormalizedEdge(const SplineCageData& cage, u32 segIdx, bool rev) {
    const SplineSegment& seg = cage.segments[segIdx];
    const Vec3f va = cage.vertices[seg.a].pos.toFloat();
    const Vec3f vb = cage.vertices[seg.b].pos.toFloat();
    const Vec3f ha = seg.ha.toFloat();
    const Vec3f hb = seg.hb.toFloat();
    const Vec3f p0 = rev ? vb : va;
    const Vec3f p3 = rev ? va : vb;
    const Vec3f hStart = rev ? hb : ha;
    const Vec3f hEnd   = rev ? ha : hb;
    const f32 ch = length(p3 - p0);
    const bool straight = (ch > 1e-12f) && (length(hStart) <= 1e-6f * ch) && (length(hEnd) <= 1e-6f * ch);
    const Vec3f p1 = straight ? mix3(p0, p3, 1.0f / 3.0f) : (p0 + hStart);
    const Vec3f p2 = straight ? mix3(p0, p3, 2.0f / 3.0f) : (p3 + hEnd);
    return {p0, p1, p2, p3};
}

CellPacket prepareGregoryPacket(const SplineCageData& cage,
                                const std::vector<SplineCellEdgeRef>& loop,
                                bool flip) {
    CellPacket pkt{};
    const u32 sides = static_cast<u32>(loop.size());
    pkt.sides = sides;
    pkt.flipSign = flip ? -1.0f : 1.0f;

    for (u32 k = 0; k < sides; ++k) {
        const auto cp = loadNormalizedEdge(cage, loop[k].edge, loop[k].reversed);
        pkt.P[3u * k + 0u] = cp[0];
        pkt.P[3u * k + 1u] = cp[1];
        pkt.P[3u * k + 2u] = cp[2];
    }

    for (u32 k = 0; k < sides; ++k) {
        const u32 prev  = (k + sides - 1u) % sides;
        const u32 next  = (k + 1u) % sides;
        const u32 next2 = (next + 1u) % sides;
        const Vec3f p0 = pkt.P[3u * k];
        const Vec3f p1 = pkt.P[3u * k + 1u];
        const Vec3f p2 = pkt.P[3u * k + 2u];
        const Vec3f p3 = pkt.P[3u * next];
        const f32 ch = std::max(1e-12f, length(p3 - p0));
        const Vec3f a0 = p1 - p0;
        const Vec3f a1 = p2 - p1;
        const Vec3f a3 = p3 - p2;
        const Vec3f t0Fallback = length(p2 - p0) > 1e-6f * ch ? (p2 - p0) : (p3 - p0);
        const Vec3f t3Fallback = length(p3 - p1) > 1e-6f * ch ? (p3 - p1) : (p3 - p0);
        const Vec3f T0 = safeUnit(length(a0) > 1e-6f * ch ? a0 : t0Fallback);
        const Vec3f T3 = safeUnit(length(a3) > 1e-6f * ch ? a3 : t3Fallback);

        const Vec3f b0Raw   = pkt.P[3u * prev + 2u] - p0;
        const Vec3f b0Chord = pkt.P[3u * prev] - p0;
        const Vec3f b0 = length(b0Raw) > 1e-6f * std::max(1e-12f, length(b0Chord)) ? b0Raw : (b0Chord * (1.0f / 3.0f));
        const Vec3f b3Raw   = pkt.P[3u * next + 1u] - p3;
        const Vec3f b3Chord = pkt.P[3u * next2] - p3;
        const Vec3f b3 = length(b3Raw) > 1e-6f * std::max(1e-12f, length(b3Chord)) ? b3Raw : (b3Chord * (1.0f / 3.0f));

        const Vec3f g0Raw = b0 - T0 * dot(b0, T0);
        const f32 h0 = length(g0Raw);
        const Vec3f g0 = h0 > 1e-7f * std::max(1.0f, ch) ? (g0Raw / std::max(h0, 1e-20f)) : Vec3f{};
        const Vec3f g3Raw = b3 - T3 * dot(b3, T3);
        const f32 h3 = length(g3Raw);
        const Vec3f g3 = h3 > 1e-7f * std::max(1.0f, ch) ? (g3Raw / std::max(h3, 1e-20f)) : Vec3f{};

        const f32 a0Len = length(a0);
        const f32 a3Len = length(a3);
        const bool hasA0 = a0Len > 1e-6f * std::max(1.0f, ch);
        const bool hasA3 = a3Len > 1e-6f * std::max(1.0f, ch);
        const f32 k0 = hasA0 ? (dot(b0, T0) / std::max(a0Len, 1e-20f)) : 0.0f;
        const f32 k3 = hasA3 ? (dot(b3, T3) / std::max(a3Len, 1e-20f)) : 0.0f;
        const Vec3f res0 = hasA0 ? Vec3f{} : (T0 * dot(b0, T0));
        const Vec3f res3 = hasA3 ? Vec3f{} : (T3 * dot(b3, T3));

        pkt.cd[2u * k + 0u] = (a1 * (2.0f * k0) + a0 * k3 + g0 * h0 + g3 * h0 + g0 * h3 + res0 * 2.0f + res3) * (1.0f / 3.0f);
        pkt.cd[2u * k + 1u] = (a3 * k0 + a1 * (2.0f * k3) + g3 * h0 + g0 * h3 + g3 * h3 + res0 + res3 * 2.0f) * (1.0f / 3.0f);
    }
    return pkt;
}

Vec3f loadB0(const CellPacket& pkt, u32 k) {
    const u32 prev = (k + pkt.sides - 1u) % pkt.sides;
    const Vec3f p0  = pkt.P[3u * k];
    const Vec3f raw = pkt.P[3u * prev + 2u] - p0;
    const Vec3f ch  = pkt.P[3u * prev] - p0;
    return length(raw) > 1e-6f * std::max(1e-12f, length(ch)) ? raw : (ch * (1.0f / 3.0f));
}

Vec3f loadB3(const CellPacket& pkt, u32 k) {
    const u32 next  = (k + 1u) % pkt.sides;
    const u32 next2 = (next + 1u) % pkt.sides;
    const Vec3f p3  = pkt.P[3u * next];
    const Vec3f raw = pkt.P[3u * next + 1u] - p3;
    const Vec3f ch  = pkt.P[3u * next2] - p3;
    return length(raw) > 1e-6f * std::max(1e-12f, length(ch)) ? raw : (ch * (1.0f / 3.0f));
}

SurfSample evalQuadGregory(const CellPacket& pkt, f32 u, f32 v) {
    const Vec3f p00 = pkt.P[0],  p10 = pkt.P[1],  p20 = pkt.P[2];
    const Vec3f p30 = pkt.P[3],  p31 = pkt.P[4],  p32 = pkt.P[5];
    const Vec3f p33 = pkt.P[6],  p23 = pkt.P[7],  p13 = pkt.P[8];
    const Vec3f p03 = pkt.P[9],  p02 = pkt.P[10], p01 = pkt.P[11];
    const Vec3f d10 = pkt.cd[0], d20 = pkt.cd[1];
    const Vec3f d11 = pkt.cd[2], d21 = pkt.cd[3];
    const Vec3f d12 = pkt.cd[4], d22 = pkt.cd[5];
    const Vec3f d13 = pkt.cd[6], d23 = pkt.cd[7];

    const Vec3f f11v = p10 + d10, f21v = p20 + d20;
    const Vec3f f21u = p31 + d11, f22u = p32 + d21;
    const Vec3f f22v = p23 + d12, f12v = p13 + d22;
    const Vec3f f12u = p02 + d13, f11u = p01 + d23;

    const f32 um = 1.0f - u, vm = 1.0f - v;
    const f32 bu0 = um * um * um, bu1 = 3.0f * um * um * u, bu2 = 3.0f * um * u * u, bu3 = u * u * u;
    const f32 bv0 = vm * vm * vm, bv1 = 3.0f * vm * vm * v, bv2 = 3.0f * vm * v * v, bv3 = v * v * v;
    const f32 dbu0 = -3.0f * um * um, dbu1 = 3.0f * um * (1.0f - 3.0f * u), dbu2 = 3.0f * u * (2.0f - 3.0f * u), dbu3 = 3.0f * u * u;
    const f32 dbv0 = -3.0f * vm * vm, dbv1 = 3.0f * vm * (1.0f - 3.0f * v), dbv2 = 3.0f * v * (2.0f - 3.0f * v), dbv3 = 3.0f * v * v;

    const f32 s00 = std::max(u + v, 1e-12f);
    const f32 s10 = std::max(um + v, 1e-12f);
    const f32 s11 = std::max(um + vm, 1e-12f);
    const f32 s01 = std::max(u + vm, 1e-12f);

    const Vec3f q11 = (f11v * u + f11u * v) / s00;
    const Vec3f q21 = (f21v * um + f21u * v) / s10;
    const Vec3f q22 = (f22v * um + f22u * vm) / s11;
    const Vec3f q12 = (f12v * u + f12u * vm) / s01;

    const Vec3f row0 = p00 * bu0 + p10 * bu1 + p20 * bu2 + p30 * bu3;
    const Vec3f row1 = p01 * bu0 + q11 * bu1 + q21 * bu2 + p31 * bu3;
    const Vec3f row2 = p02 * bu0 + q12 * bu1 + q22 * bu2 + p32 * bu3;
    const Vec3f row3 = p03 * bu0 + p13 * bu1 + p23 * bu2 + p33 * bu3;
    const Vec3f pos  = row0 * bv0 + row1 * bv1 + row2 * bv2 + row3 * bv3;

    Vec3f du{}, dv{};
    if (v <= 1e-6f) {
        du = bezDeriv(p00, p10, p20, p30, u);
        dv = bezEval(loadB0(pkt, 0), d10, d20, loadB3(pkt, 0), u) * 3.0f;
    } else if (v >= 1.0f - 1e-6f) {
        du = bezDeriv(p03, p13, p23, p33, u);
        dv = bezEval(loadB3(pkt, 2), d22, d12, loadB0(pkt, 2), u) * -3.0f;
    } else if (u <= 1e-6f) {
        dv = bezDeriv(p00, p01, p02, p03, v);
        du = bezEval(loadB3(pkt, 3), d23, d13, loadB0(pkt, 3), v) * 3.0f;
    } else if (u >= 1.0f - 1e-6f) {
        dv = bezDeriv(p30, p31, p32, p33, v);
        du = bezEval(loadB0(pkt, 1), d11, d21, loadB3(pkt, 1), v) * -3.0f;
    } else {
        const Vec3f dq11u = (f11v - f11u) * (v / (s00 * s00));
        const Vec3f dq11v = (f11u - f11v) * (u / (s00 * s00));
        const Vec3f dq21u = (f21u - f21v) * (v / (s10 * s10));
        const Vec3f dq21v = (f21u - f21v) * (um / (s10 * s10));
        const Vec3f dq22u = (f22u - f22v) * (vm / (s11 * s11));
        const Vec3f dq22v = (f22v - f22u) * (um / (s11 * s11));
        const Vec3f dq12u = (f12v - f12u) * (vm / (s01 * s01));
        const Vec3f dq12v = (f12v - f12u) * (u / (s01 * s01));

        const Vec3f drow0u = p00 * dbu0 + p10 * dbu1 + p20 * dbu2 + p30 * dbu3;
        const Vec3f drow1u = p01 * dbu0 + q11 * dbu1 + q21 * dbu2 + p31 * dbu3 + dq11u * bu1 + dq21u * bu2;
        const Vec3f drow2u = p02 * dbu0 + q12 * dbu1 + q22 * dbu2 + p32 * dbu3 + dq12u * bu1 + dq22u * bu2;
        const Vec3f drow3u = p03 * dbu0 + p13 * dbu1 + p23 * dbu2 + p33 * dbu3;
        du = drow0u * bv0 + drow1u * bv1 + drow2u * bv2 + drow3u * bv3;
        dv = row0 * dbv0 + row1 * dbv1 + row2 * dbv2 + row3 * dbv3
           + (dq11v * bu1 + dq21v * bu2) * bv1 + (dq12v * bu1 + dq22v * bu2) * bv2;
    }
    return {pos, safeNorm(cross(du, dv)) * pkt.flipSign};
}

Vec3f evalTriPos(const CellPacket& pkt, f32 w1, f32 w2) {
    const f32 w0 = std::max(0.0f, 1.0f - w1 - w2);
    const Vec3f p300 = pkt.P[0], p210 = pkt.P[1], p120 = pkt.P[2];
    const Vec3f p030 = pkt.P[3], p021 = pkt.P[4], p012 = pkt.P[5];
    const Vec3f p003 = pkt.P[6], p102 = pkt.P[7], p201 = pkt.P[8];
    const Vec3f d10 = pkt.cd[0], d20 = pkt.cd[1];
    const Vec3f d11 = pkt.cd[2], d21 = pkt.cd[3];
    const Vec3f d12 = pkt.cd[4], d22 = pkt.cd[5];

    const Vec3f c0a = ((p210 + d10) * 3.0f - p201) * 0.5f;
    const Vec3f c0b = ((p120 + d20) * 3.0f - p021) * 0.5f;
    const Vec3f c1a = ((p021 + d11) * 3.0f - p120) * 0.5f;
    const Vec3f c1b = ((p012 + d21) * 3.0f - p102) * 0.5f;
    const Vec3f c2a = ((p102 + d12) * 3.0f - p012) * 0.5f;
    const Vec3f c2b = ((p201 + d22) * 3.0f - p210) * 0.5f;

    const Vec3f C0 = (c0a * w0 + c0b * w1) / std::max(w0 + w1, 1e-12f);
    const Vec3f C1 = (c1a * w1 + c1b * w2) / std::max(w1 + w2, 1e-12f);
    const Vec3f C2 = (c2a * w2 + c2b * w0) / std::max(w2 + w0, 1e-12f);
    const f32 W0 = (w0 * w1) * (w0 * w1);
    const f32 W1 = (w1 * w2) * (w1 * w2);
    const f32 W2 = (w2 * w0) * (w2 * w0);
    const f32 Wsum = W0 + W1 + W2;
    const Vec3f C = (Wsum > 1e-24f)
        ? ((C0 * W0 + C1 * W1 + C2 * W2) / std::max(Wsum, 1e-24f))
        : ((c0a + c0b + c1a + c1b + c2a + c2b) * (1.0f / 6.0f));

    const f32 w02 = w0 * w0, w12 = w1 * w1, w22 = w2 * w2;
    return p300 * (w02 * w0) + p030 * (w12 * w1) + p003 * (w22 * w2)
         + (p210 * (w02 * w1) + p120 * (w0 * w12) + p021 * (w12 * w2)
          + p012 * (w1 * w22) + p102 * (w22 * w0) + p201 * (w2 * w02)) * 3.0f
         + C * (6.0f * w0 * w1 * w2);
}

SurfSample evalTriGregory(const CellPacket& pkt, f32 w1, f32 w2) {
    const f32 w0 = std::max(0.0f, 1.0f - w1 - w2);
    const Vec3f pos = evalTriPos(pkt, w1, w2);
    Vec3f n{};
    if (w2 <= 1e-5f) {
        const Vec3f tU = bezDeriv(pkt.P[0], pkt.P[1], pkt.P[2], pkt.P[3], w1);
        const Vec3f tV = bezEval(loadB0(pkt, 0), pkt.cd[0], pkt.cd[1], loadB3(pkt, 0), w1) * 3.0f;
        n = cross(tU, tV);
    } else if (w0 <= 1e-5f) {
        const Vec3f tU = bezDeriv(pkt.P[3], pkt.P[4], pkt.P[5], pkt.P[6], w2);
        const Vec3f tV = bezEval(loadB0(pkt, 1), pkt.cd[2], pkt.cd[3], loadB3(pkt, 1), w2) * 3.0f;
        n = cross(tU, tV);
    } else if (w1 <= 1e-5f) {
        const Vec3f tU = bezDeriv(pkt.P[6], pkt.P[7], pkt.P[8], pkt.P[0], w0);
        const Vec3f tV = bezEval(loadB0(pkt, 2), pkt.cd[4], pkt.cd[5], loadB3(pkt, 2), w0) * 3.0f;
        n = cross(tU, tV);
    } else {
        const f32 h = std::min(1e-3f, 0.25f * std::min(w0, std::min(w1, w2)));
        const Vec3f du = evalTriPos(pkt, w1 + h, w2) - evalTriPos(pkt, w1 - h, w2);
        const Vec3f dv = evalTriPos(pkt, w1, w2 + h) - evalTriPos(pkt, w1, w2 - h);
        n = cross(du, dv);
    }
    return {pos, safeNorm(n) * pkt.flipSign};
}

Vec3f evalPentPos(const CellPacket& pkt, f32 x, f32 y) {
    constexpr f32 scaleL = 1.051462224f;
    constexpr f32 alphaH = 2.472135955f;
    f32 d[5]{};
    for (u32 i = 0; i < 5u; ++i) {
        const u32 j = (i + 1u) % 5u;
        const f32 ax = kPentVX[i], ay = kPentVY[i], bx = kPentVX[j], by = kPentVY[j];
        d[i] = std::abs(((ay - by) * x + (bx - ax) * y + (ax * by - bx * ay)) * scaleL);
    }
    for (u32 i = 0; i < 5u; ++i) {
        if (d[i] < 1e-5f) {
            const f32 dp = d[(i + 4u) % 5u];
            const f32 dn = d[(i + 1u) % 5u];
            const f32 s  = dp / std::max(dp + dn, 1e-12f);
            const u32 next = (i + 1u) % 5u;
            return bezEval(pkt.P[3u * i], pkt.P[3u * i + 1u], pkt.P[3u * i + 2u], pkt.P[3u * next], s);
        }
    }
    f32 sumW = 0.0f;
    Vec3f acc{};
    for (u32 k = 0; k < 5u; ++k) {
        f32 w = 1.0f;
        for (u32 j = 0; j < 5u; ++j) {
            if (j != k) w *= d[j] * d[j];
        }
        const u32 prev = (k + 4u) % 5u, next = (k + 1u) % 5u;
        const u32 opp0 = (k + 3u) % 5u, opp1 = (k + 2u) % 5u;
        const f32 s  = d[prev] / std::max(d[prev] + d[next], 1e-12f);
        const f32 d2 = d[opp1], d3 = d[opp0];
        const f32 h  = d[k] / std::max(d[k] + alphaH * (d2 * d3) / std::max(d2 + d3, 1e-12f), 1e-12f);

        const Vec3f A = bezEval(pkt.P[3u * k], pkt.P[3u * k + 1u], pkt.P[3u * k + 2u], pkt.P[3u * next], s);
        const u32 o0n = (opp0 + 1u) % 5u;
        const Vec3f opP0 = pkt.P[3u * o0n];
        const Vec3f opP1 = bezEval(pkt.P[3u * opp0], pkt.P[3u * opp0 + 1u], pkt.P[3u * opp0 + 2u], opP0, 0.5f);
        const Vec3f opP2 = pkt.P[3u * opp0];
        const Vec3f opP3 = bezEval(pkt.P[3u * opp1], pkt.P[3u * opp1 + 1u], pkt.P[3u * opp1 + 2u], opP2, 0.5f);
        const Vec3f opP4 = pkt.P[3u * opp1];
        const Vec3f B = lagrange5(opP0, opP1, opP2, opP3, opP4, s);

        const Vec3f chord = B - A;
        const Vec3f rawDA = bezEval(loadB0(pkt, k), pkt.cd[2u * k], pkt.cd[2u * k + 1u], loadB3(pkt, k), s) * 3.0f;
        const Vec3f dirA  = safeNorm(rawDA);
        const Vec3f dA    = dirA * idealSpeed(chord, dirA);

        const Vec3f eNextEnd = pkt.P[3u * ((next + 1u) % 5u)];
        const Vec3f dB0 = safeNorm(pkt.P[3u * prev] - pkt.P[3u * prev + 1u]);
        const Vec3f dB1 = safeNorm(eNextEnd - pkt.P[3u * next + 2u]);
        const Vec3f dirB = safeNorm(mix3(dB0, dB1, s));
        const Vec3f dB   = dirB * idealSpeed(-chord, -dirB);

        const Vec3f Rk = hermiteEval(A, B, dA, dB, h);
        acc = acc + Rk * w;
        sumW += w;
    }
    return acc / std::max(sumW, 1e-24f);
}

SurfSample evalPentGregory(const CellPacket& pkt, f32 x, f32 y) {
    constexpr f32 scaleL = 1.051462224f;
    f32 d[5]{};
    f32 minD = 1e9f;
    u32 minK = 0;
    for (u32 i = 0; i < 5u; ++i) {
        const u32 j = (i + 1u) % 5u;
        const f32 ax = kPentVX[i], ay = kPentVY[i], bx = kPentVX[j], by = kPentVY[j];
        d[i] = std::abs(((ay - by) * x + (bx - ax) * y + (ax * by - bx * ay)) * scaleL);
        if (d[i] < minD) {
            minD = d[i];
            minK = i;
        }
    }
    const Vec3f pos = evalPentPos(pkt, x, y);
    Vec3f n{};
    if (minD <= 1e-4f) {
        const u32 k    = minK;
        const u32 next = (k + 1u) % 5u;
        const f32 dp   = d[(k + 4u) % 5u];
        const f32 dn   = d[next];
        const f32 s    = dp / std::max(dp + dn, 1e-12f);
        const Vec3f tU = bezDeriv(pkt.P[3u * k], pkt.P[3u * k + 1u], pkt.P[3u * k + 2u], pkt.P[3u * next], s);
        const Vec3f tV = bezEval(loadB0(pkt, k), pkt.cd[2u * k], pkt.cd[2u * k + 1u], loadB3(pkt, k), s) * 3.0f;
        n = cross(tU, tV);
    } else {
        const f32 h = std::min(2e-3f, 0.25f * minD);
        const Vec3f du = evalPentPos(pkt, x + h, y) - evalPentPos(pkt, x - h, y);
        const Vec3f dv = evalPentPos(pkt, x, y + h) - evalPentPos(pkt, x, y - h);
        n = cross(du, dv);
    }
    return {pos, safeNorm(n) * pkt.flipSign};
}

Vec3f evalDigonPos(const CellPacket& pkt, f32 u, f32 v) {
    const Vec3f e00 = pkt.P[0], e01 = pkt.P[1], e02 = pkt.P[2], e03 = pkt.P[3];
    const Vec3f e10 = pkt.P[3], e11 = pkt.P[4], e12 = pkt.P[5], e13 = pkt.P[0];
    const Vec3f A = bezEval(e00, e01, e02, e03, u);
    const Vec3f B = bezEval(e13, e12, e11, e10, u);
    if (u <= 1e-5f || u >= 1.0f - 1e-5f) return A;
    const Vec3f chord = B - A;
    const Vec3f raw0 = bezEval(loadB0(pkt, 0), pkt.cd[0], pkt.cd[1], loadB3(pkt, 0), u) * 3.0f;
    const Vec3f raw1 = bezEval(loadB3(pkt, 1), pkt.cd[3], pkt.cd[2], loadB0(pkt, 1), u) * 3.0f;
    const Vec3f dir0 = safeNorm(raw0);
    const Vec3f dir1 = safeNorm(raw1);
    const Vec3f d0   = dir0 * idealSpeed(chord, dir0);
    const Vec3f d1   = -dir1 * idealSpeed(-chord, dir1);
    return hermiteEval(A, B, d0, d1, v);
}

SurfSample evalDigonGregory(const CellPacket& pkt, f32 u, f32 v) {
    const Vec3f e00 = pkt.P[0], e01 = pkt.P[1], e02 = pkt.P[2], e03 = pkt.P[3];
    const Vec3f e10 = pkt.P[3], e11 = pkt.P[4], e12 = pkt.P[5], e13 = pkt.P[0];
    const Vec3f pos = evalDigonPos(pkt, u, v);
    Vec3f n{};
    if (u <= 1e-5f) {
        n = cross(e01 - e00, e12 - e13);
    } else if (u >= 1.0f - 1e-5f) {
        n = cross(e03 - e02, e10 - e11);
    } else if (v <= 1e-5f) {
        const Vec3f tU = bezDeriv(e00, e01, e02, e03, u);
        const Vec3f tV = bezEval(loadB0(pkt, 0), pkt.cd[0], pkt.cd[1], loadB3(pkt, 0), u) * 3.0f;
        n = cross(tU, tV);
    } else if (v >= 1.0f - 1e-5f) {
        const Vec3f tU = bezDeriv(e13, e12, e11, e10, u);
        const Vec3f tV = bezEval(loadB3(pkt, 1), pkt.cd[3], pkt.cd[2], loadB0(pkt, 1), u) * 3.0f;
        n = cross(tV, tU);
    } else {
        const f32 hu = std::min(1e-3f, 0.25f * std::min(u, 1.0f - u));
        const f32 hv = std::min(1e-3f, 0.25f * std::min(v, 1.0f - v));
        const Vec3f du = evalDigonPos(pkt, u + hu, v) - evalDigonPos(pkt, u - hu, v);
        const Vec3f dv = evalDigonPos(pkt, u, v + hv) - evalDigonPos(pkt, u, v - hv);
        n = cross(du, dv);
    }
    return {pos, safeNorm(n) * pkt.flipSign};
}

// Closed-shell component volume orientation (consistent edge-manifold BFS + positive signed volume,
// matching index.html fastPatchClosedOrient so closed SplinePatch solids always have outward winding!)
std::vector<bool> computeClosedCellFlips(const SplineCageData& cage, const std::vector<SplineCell>& cells) {
    std::vector<bool> flips(cells.size(), false);
    if (cells.empty() || cage.vertices.empty()) return flips;

    struct EdgeUse {
        u32  cell     = 0;
        bool reversed = false;
    };
    std::unordered_map<u32, std::vector<EdgeUse>> inc;
    for (u32 ci = 0; ci < static_cast<u32>(cells.size()); ++ci) {
        if (cells[ci].loops.empty()) continue;
        for (const auto& r : cells[ci].loops[0]) {
            inc[r.edge].push_back(EdgeUse{ci, r.reversed});
        }
    }
    if (inc.empty()) return flips;

    // Build cell adjacency across manifold edges (exact incidence == 2) and track which cells touch open/non-manifold edges
    std::vector<bool> cellTouchesBoundary(cells.size(), false);
    struct AdjEdge {
        u32  neighbor = 0;
        bool sameDir  = false; // true if both cells traverse the shared edge in the same direction (one must flip)
    };
    std::vector<std::vector<AdjEdge>> adj(cells.size());
    for (const auto& [edge, list] : inc) {
        if (list.size() == 2u) {
            const EdgeUse& a = list[0];
            const EdgeUse& b = list[1];
            if (a.cell == b.cell) {
                cellTouchesBoundary[a.cell] = true;
                continue;
            }
            const bool sameDir = (a.reversed == b.reversed);
            adj[a.cell].push_back(AdjEdge{b.cell, sameDir});
            adj[b.cell].push_back(AdjEdge{a.cell, sameDir});
        } else {
            for (const EdgeUse& u : list) cellTouchesBoundary[u.cell] = true;
        }
    }

    const Vec3d origin = cage.vertices[0].pos;
    auto cellSignedVol = [&](u32 ci) -> f64 {
        if (cells[ci].loops.empty()) return 0.0;
        const auto& loop = cells[ci].loops[0];
        std::vector<Vec3d> pts;
        pts.reserve(loop.size() * 2u);
        for (const auto& r : loop) {
            const auto cp = loadNormalizedEdge(cage, r.edge, r.reversed);
            const Vec3f mid = bezEval(cp[0], cp[1], cp[2], cp[3], 0.5f);
            pts.push_back({cp[0].x, cp[0].y, cp[0].z});
            pts.push_back({mid.x, mid.y, mid.z});
        }
        const size_t m = pts.size();
        if (m < 3u) return 0.0;
        Vec3d centroid{};
        for (const auto& p : pts) centroid = centroid + p;
        centroid = centroid * (1.0 / static_cast<f64>(m));
        const Vec3d o = centroid - origin;
        f64 vol = 0.0;
        for (size_t i = 0; i < m; ++i) {
            const Vec3d a = pts[i] - origin;
            const Vec3d b = pts[(i + 1u) % m] - origin;
            vol += dot(o, cross(a, b)) / 6.0;
        }
        return vol;
    };

    // Per connected component: orient cells consistently across shared edges via BFS;
    // if the component is a closed orientable shell, ensure positive signed volume (outward normals).
    std::vector<u8> visited(cells.size(), 0u);
    std::vector<u32> queue;
    queue.reserve(cells.size());
    for (u32 start = 0; start < static_cast<u32>(cells.size()); ++start) {
        if (visited[start]) continue;
        queue.clear();
        std::vector<u32> comp;
        visited[start] = 1u;
        flips[start] = false;
        queue.push_back(start);
        bool isClosed = !cellTouchesBoundary[start];
        bool isOrientable = true;

        for (size_t qi = 0; qi < queue.size(); ++qi) {
            const u32 u = queue[qi];
            comp.push_back(u);
            if (cellTouchesBoundary[u]) isClosed = false;
            for (const AdjEdge& ae : adj[u]) {
                const bool wantFlip = ae.sameDir ? !flips[u] : flips[u];
                if (!visited[ae.neighbor]) {
                    visited[ae.neighbor] = 1u;
                    flips[ae.neighbor] = wantFlip;
                    queue.push_back(ae.neighbor);
                } else if (flips[ae.neighbor] != wantFlip) {
                    isOrientable = false;
                }
            }
        }

        if (!isClosed || !isOrientable) {
            // Open or non-orientable sheet: keep authored orientation
            for (u32 ci : comp) flips[ci] = false;
            continue;
        }

        f64 compVol = 0.0;
        for (u32 ci : comp) {
            const f64 v = cellSignedVol(ci);
            compVol += flips[ci] ? -v : v;
        }
        if (compVol < 0.0) {
            for (u32 ci : comp) flips[ci] = !flips[ci];
        }
    }
    return flips;
}

std::vector<f64> edgeArcTable(const SplineCageData& cage, u32 segIdx, bool rev, u32 subdiv) {
    const auto cp = loadNormalizedEdge(cage, segIdx, rev);
    std::vector<f64> arc(subdiv + 1, 0.0);
    Vec3f prev = cp[0];
    for (u32 i = 1; i <= subdiv; ++i) {
        const Vec3f p = bezEval(cp[0], cp[1], cp[2], cp[3], static_cast<f32>(i) / static_cast<f32>(subdiv));
        arc[i] = arc[i - 1] + static_cast<f64>(length(p - prev));
        prev = p;
    }
    const f64 total = arc[subdiv];
    if (total > 1e-12) {
        for (f64& v : arc) v /= total;
    } else {
        for (u32 i = 0; i <= subdiv; ++i) arc[i] = static_cast<f64>(i) / static_cast<f64>(subdiv);
    }
    return arc;
}

Vec2f evalPentMVC(f32 x, f32 y, const std::vector<Vec2f>& corners) {
    f64 w[5]{};
    f64 sum = 0.0;
    for (int k = 0; k < 5; ++k) {
        const f64 dx = kPentVX[k] - x, dy = kPentVY[k] - y;
        if (std::hypot(dx, dy) < 1e-7) return corners[k];
    }
    for (int k = 0; k < 5; ++k) {
        const int prev = (k + 4) % 5, next = (k + 1) % 5;
        const f64 vx = kPentVX[k] - x, vy = kPentVY[k] - y, r = std::hypot(vx, vy);
        const f64 px = kPentVX[prev] - x, py = kPentVY[prev] - y, rp = std::hypot(px, py);
        const f64 nx = kPentVX[next] - x, ny = kPentVY[next] - y, rn = std::hypot(nx, ny);
        const f64 t1 = std::tan(0.5 * std::acos(std::clamp((px * vx + py * vy) / (rp * r), -1.0, 1.0)));
        const f64 t2 = std::tan(0.5 * std::acos(std::clamp((vx * nx + vy * ny) / (r * rn), -1.0, 1.0)));
        w[k] = (t1 + t2) / r;
        sum += w[k];
    }
    f64 u = 0.0, v = 0.0;
    const f64 invS = sum > 1e-12 ? (1.0 / sum) : 1.0;
    for (int k = 0; k < 5; ++k) {
        const f64 wk = w[k] * invS;
        u += wk * corners[k].x;
        v += wk * corners[k].y;
    }
    return {static_cast<f32>(u), static_cast<f32>(v)};
}

// Simple 2D ear-clipping triangulator for planar flat caps (>5 sides)
void triangulatePlanarPolygon2D(const std::vector<Vec2f>& poly, std::vector<u32>& outTris) {
    const size_t n = poly.size();
    if (n < 3) return;
    f64 area2 = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const Vec2f& a = poly[i];
        const Vec2f& b = poly[(i + 1) % n];
        area2 += static_cast<f64>(a.x) * b.y - static_cast<f64>(b.x) * a.y;
    }
    const f32 orient = area2 >= 0.0 ? 1.0f : -1.0f;

    std::vector<u32> idx(n);
    std::iota(idx.begin(), idx.end(), 0u);

    auto cross2 = [](Vec2f a, Vec2f b, Vec2f c) -> f32 {
        return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    };
    auto pointInTri = [&](Vec2f p, Vec2f a, Vec2f b, Vec2f c) -> bool {
        const f32 c0 = cross2(a, b, p) * orient;
        const f32 c1 = cross2(b, c, p) * orient;
        const f32 c2 = cross2(c, a, p) * orient;
        return c0 >= -1e-6f && c1 >= -1e-6f && c2 >= -1e-6f;
    };

    size_t guard = n * n + 16;
    while (idx.size() > 3 && guard-- > 0) {
        bool clipped = false;
        const size_t m = idx.size();
        for (size_t i = 0; i < m; ++i) {
            const u32 ia = idx[(i + m - 1) % m];
            const u32 ib = idx[i];
            const u32 ic = idx[(i + 1) % m];
            const Vec2f& a = poly[ia];
            const Vec2f& b = poly[ib];
            const Vec2f& c = poly[ic];
            if (cross2(a, b, c) * orient <= 1e-8f) continue;

            bool containsOther = false;
            for (size_t j = 0; j < m; ++j) {
                const u32 ip = idx[j];
                if (ip == ia || ip == ib || ip == ic) continue;
                if (pointInTri(poly[ip], a, b, c)) {
                    containsOther = true;
                    break;
                }
            }
            if (!containsOther) {
                outTris.push_back(ia);
                outTris.push_back(ib);
                outTris.push_back(ic);
                idx.erase(idx.begin() + static_cast<ptrdiff_t>(i));
                clipped = true;
                break;
            }
        }
        if (!clipped) {
            // Degenerate fallback fan
            for (size_t i = 1; i + 1 < idx.size(); ++i) {
                outTris.push_back(idx[0]);
                outTris.push_back(idx[i]);
                outTris.push_back(idx[i + 1]);
            }
            return;
        }
    }
    if (idx.size() == 3) {
        outTris.push_back(idx[0]);
        outTris.push_back(idx[1]);
        outTris.push_back(idx[2]);
    }
}

using CellLoop = std::vector<SplineCellEdgeRef>;

u32 cellEdgeStart(const SplineCageData& cage, SplineCellEdgeRef ref) {
    const auto& edge = cage.segments[ref.edge];
    return ref.reversed ? edge.b : edge.a;
}

Vec3d cellCurvePoint(const SplineCageData& cage, SplineCellEdgeRef ref, f64 t) {
    const auto& edge = cage.segments[ref.edge];
    if (ref.reversed) t = 1.0 - t;
    const Vec3d a = cage.vertices[edge.a].pos, b = cage.vertices[edge.b].pos;
    const f64 u = 1.0 - t;
    return a * (u*u*u) + (a + edge.ha) * (3*u*u*t)
         + (b + edge.hb) * (3*u*t*t) + b * (t*t*t);
}

int cellProjectionAxis(const SplineCageData& cage, const CellLoop& loop) {
    const Vec3d origin = cage.vertices[cellEdgeStart(cage, loop.front())].pos;
    Vec3d normal{};
    Vec3d prev = cellCurvePoint(cage, loop.back(), 0.875) - origin;
    for (auto ref : loop) for (u32 k = 0; k < 8; ++k) {
        const Vec3d p = cellCurvePoint(cage, ref, f64(k) / 8.0) - origin;
        normal = normal + cross(prev, p);
        prev = p;
    }
    if (std::abs(normal.x) >= std::abs(normal.y) && std::abs(normal.x) >= std::abs(normal.z)) return 0;
    return std::abs(normal.y) >= std::abs(normal.z) ? 1 : 2;
}

std::array<f64, 2> cellProject(Vec3d p, int axis) {
    if (axis == 0) return {p.y, p.z};
    if (axis == 1) return {p.z, p.x};
    return {p.x, p.y};
}

f64 scalarCubic(const std::array<f64, 4>& c, f64 t) {
    const f64 u = 1.0 - t;
    return u*u*u*c[0] + 3*u*u*t*c[1] + 3*u*t*t*c[2] + t*t*t*c[3];
}

// Split the cubic at its Y extrema. Each resulting interval has at most one
// ray crossing, including arbitrarily small holes; no sampled-polyline fill
// approximation can accidentally classify a chord through a hole as material.
bool cellLoopContains(const SplineCageData& cage, const CellLoop& loop, Vec3d point, int axis) {
    bool inside = false;
    for (auto ref : loop) {
        const auto& edge = cage.segments[ref.edge];
        const Vec3d a = cage.vertices[edge.a].pos - point;
        const Vec3d b = cage.vertices[edge.b].pos - point;
        const std::array<Vec3d, 4> cp{a, a + edge.ha, b + edge.hb, b};
        std::array<f64, 4> x{}, y{};
        for (u32 i = 0; i < 4; ++i) {
            const auto p = cellProject(cp[i], axis);
            x[i] = p[0]; y[i] = p[1];
        }
        const f64 d0 = y[1]-y[0], d1 = y[2]-y[1], d2 = y[3]-y[2];
        const f64 qa = d0 - 2*d1 + d2, qb = 2*(d1-d0), qc = d0;
        const f64 eps = 32 * std::numeric_limits<f64>::epsilon()
                      * std::max({std::abs(qa), std::abs(qb), std::abs(qc)});
        std::array<f64, 4> knots{0.0, 1.0};
        size_t knotCount = 2;
        const auto addRoot = [&](f64 t) { if (t > 0.0 && t < 1.0) knots[knotCount++] = t; };
        if (std::abs(qa) <= eps) {
            if (std::abs(qb) > eps) addRoot(-qc / qb);
        } else {
            const f64 disc = qb*qb - 4*qa*qc;
            if (disc >= 0.0) {
                const f64 q = -0.5 * (qb + std::copysign(std::sqrt(disc), qb));
                addRoot(q / qa);
                if (q != 0.0) addRoot(qc / q);
            }
        }
        std::sort(knots.begin(), knots.begin() + static_cast<ptrdiff_t>(knotCount));
        for (size_t i = 1; i < knotCount; ++i) {
            f64 lo = knots[i-1], hi = knots[i];
            const bool positive = scalarCubic(y, lo) > 0.0;
            if (positive == (scalarCubic(y, hi) > 0.0)) continue;
            for (u32 it = 0; it < 52; ++it) {
                const f64 mid = (lo + hi) * 0.5;
                if ((scalarCubic(y, mid) > 0.0) == positive) lo = mid;
                else hi = mid;
            }
            if (scalarCubic(x, (lo + hi) * 0.5) > 0.0) inside = !inside;
        }
    }
    return inside;
}

f64 cellLoopSignedArea(const SplineCageData& cage, const CellLoop& loop, int axis) {
    const Vec3d origin = cage.vertices[cellEdgeStart(cage, loop.front())].pos;
    // Three-point Gauss integration is exact for the degree-five cubic area
    // integrand. Translation removes cancellation for distant small cages.
    constexpr f64 nodes[]{0.112701665379258311, 0.5, 0.887298334620741689};
    constexpr f64 weights[]{5.0/18.0, 4.0/9.0, 5.0/18.0};
    f64 area = 0.0;
    for (auto ref : loop) {
        const auto& edge = cage.segments[ref.edge];
        const Vec3d a = cage.vertices[edge.a].pos - origin;
        const Vec3d b = cage.vertices[edge.b].pos - origin;
        const std::array<Vec3d, 4> cp{a, a + edge.ha, b + edge.hb, b};
        for (u32 k = 0; k < 3; ++k) {
            const f64 t = nodes[k], u = 1.0 - t;
            const auto p = cellProject(cp[0]*(u*u*u) + cp[1]*(3*u*u*t) + cp[2]*(3*u*t*t) + cp[3]*(t*t*t), axis);
            const auto d = cellProject((cp[1]-cp[0])*(3*u*u) + (cp[2]-cp[1])*(6*u*t) + (cp[3]-cp[2])*(3*t*t), axis);
            area += (ref.reversed ? -1.0 : 1.0) * weights[k] * (p[0]*d[1] - p[1]*d[0]);
        }
    }
    return area * 0.5;
}

using ProjectedCubic = std::array<Vec2d, 4>;

ProjectedCubic cellProjectedCubic(const SplineCageData& cage, u32 si, Vec3d origin, int axis) {
    const auto& edge = cage.segments[si];
    const Vec3d a = cage.vertices[edge.a].pos - origin;
    const Vec3d b = cage.vertices[edge.b].pos - origin;
    ProjectedCubic result;
    const std::array<Vec3d, 4> points{a, a + edge.ha, b + edge.hb, b};
    for (u32 k = 0; k < 4; ++k) {
        const auto p = cellProject(points[k], axis);
        result[k] = {p[0], p[1]};
    }
    return result;
}

std::pair<ProjectedCubic, ProjectedCubic> splitProjectedCubic(const ProjectedCubic& c) {
    const auto a = (c[0]+c[1])*0.5, b = (c[1]+c[2])*0.5, d = (c[2]+c[3])*0.5;
    const auto e = (a+b)*0.5, f = (b+d)*0.5, m = (e+f)*0.5;
    return {{c[0], a, e, m}, {m, f, d, c[3]}};
}

// Conservative Bezier-hull intersection certificate. Only common authored
// endpoints may touch. Unresolved contact at floating-point precision rejects
// the path; midpoint membership alone must never admit a path through a hole.
bool cellCurvesIntersect(const SplineCageData& cage, u32 pathEdge, u32 boundaryEdge, int axis) {
    const auto& a = cage.segments[pathEdge];
    const auto& b = cage.segments[boundaryEdge];
    const Vec3d origin = cage.vertices[a.a].pos;
    const auto ac = cellProjectedCubic(cage, pathEdge, origin, axis);
    const auto bc = cellProjectedCubic(cage, boundaryEdge, origin, axis);
    f64 scale = 0.0;
    for (const auto& c : {ac, bc}) for (auto p : c) scale = std::max({scale, std::abs(p.x), std::abs(p.y)});
    const f64 tolerance = 128 * std::numeric_limits<f64>::epsilon() * scale;
    std::vector<Vec2d> shared;
    if (a.a == b.a || a.a == b.b) shared.push_back(ac[0]);
    if (a.b == b.a || a.b == b.b) shared.push_back(ac[3]);
    struct Pair { ProjectedCubic a, b; u32 depth; Vec2d origin; };
    std::vector<Pair> pending{{ac, bc, 0, {}}};
    const auto bounds = [](const ProjectedCubic& c) {
        std::array<f64, 4> r{c[0].x, c[0].y, c[0].x, c[0].y};
        for (auto p : c) {
            r[0] = std::min(r[0], p.x); r[1] = std::min(r[1], p.y);
            r[2] = std::max(r[2], p.x); r[3] = std::max(r[3], p.y);
        }
        return r;
    };
    while (!pending.empty()) {
        Pair pair = pending.back();
        pending.pop_back();
        auto x = bounds(pair.a), y = bounds(pair.b);
        if (!shared.empty()) {
            // A tangent leaving a shared endpoint has a second-order distance
            // from its boundary. Subdivide relative to that endpoint so the
            // distance is not rounded away by an unrelated opposite endpoint.
            const Vec2d centre{(std::max(x[0], y[0])+std::min(x[2], y[2]))*0.5,
                               (std::max(x[1], y[1])+std::min(x[3], y[3]))*0.5};
            Vec2d nearest = shared.front();
            f64 best = std::numeric_limits<f64>::max();
            for (auto p : shared) {
                const Vec2d d = p - pair.origin - centre;
                const f64 distance = std::max(std::abs(d.x), std::abs(d.y));
                if (distance < best) { best = distance; nearest = p; }
            }
            const Vec2d delta = nearest - pair.origin;
            if (delta.x != 0.0 || delta.y != 0.0) {
                for (auto& p : pair.a) p = p - delta;
                for (auto& p : pair.b) p = p - delta;
                pair.origin = nearest;
                x = bounds(pair.a); y = bounds(pair.b);
            }
        }
        const f64 loX = std::max(x[0], y[0]);
        const f64 loY = std::max(x[1], y[1]);
        const f64 hiX = std::min(x[2], y[2]);
        const f64 hiY = std::min(x[3], y[3]);
        if (loX > hiX || loY > hiY) continue;
        bool endpointOnly = false;
        for (auto absolute : shared) {
            const Vec2d p = absolute - pair.origin;
            endpointOnly |= loX >= p.x-4*tolerance && hiX <= p.x+4*tolerance
                         && loY >= p.y-4*tolerance && hiY <= p.y+4*tolerance;
        }
        if (endpointOnly) continue;
        const f64 spanA = std::max(x[2]-x[0], x[3]-x[1]);
        const f64 spanB = std::max(y[2]-y[0], y[3]-y[1]);
        if (std::max(spanA, spanB) <= tolerance || pair.depth >= 128) return true;
        if (spanA >= spanB) {
            const auto halves = splitProjectedCubic(pair.a);
            pending.push_back({halves.second, pair.b, pair.depth+1, pair.origin});
            pending.push_back({halves.first, pair.b, pair.depth+1, pair.origin});
        } else {
            const auto halves = splitProjectedCubic(pair.b);
            pending.push_back({pair.a, halves.second, pair.depth+1, pair.origin});
            pending.push_back({pair.a, halves.first, pair.depth+1, pair.origin});
        }
    }
    return false;
}

CellLoop cellLoopPath(const CellLoop& loop, size_t from, size_t to) {
    CellLoop result;
    size_t i = from;
    do {
        result.push_back(loop[i]);
        i = (i + 1) % loop.size();
    } while (i != to);
    return result;
}

bool insertSplineCellPath(const SplineCageData& cage, std::vector<SplineCell>& cells,
                          std::span<const SplineCellEdgeRef> path);

// Fallback cell builder when a SplineCageData has no explicit sourceCells:
// 1) Closed authored sequences (fixing edge reversal so loop vertices chain end-to-end).
// 2) Minimal chordless cycles (2..5 sides) over the 3D segment graph for wireframe cages.
std::vector<SplineCell> resolveFallbackCells(const SplineCageData& cage) {
    std::vector<SplineCell> cells;
    for (const auto& seq : cage.sequences) {
        if (!seq.closed || seq.segments.size() < 2) continue;
        SplineCell cell{};
        std::vector<SplineCellEdgeRef> loop;
        loop.reserve(seq.segments.size());
        u32 curV = seq.first;
        if (curV == kInvalidU32 && seq.segments[0] < cage.segments.size()) {
            const auto& s0 = cage.segments[seq.segments[0]];
            if (seq.segments.size() >= 2 && seq.segments[1] < cage.segments.size()) {
                const auto& s1 = cage.segments[seq.segments[1]];
                curV = (s0.b == s1.a || s0.b == s1.b) ? s0.a : s0.b;
            } else {
                curV = s0.a;
            }
        }
        const u32 firstV = curV;
        bool ok = true;
        for (u32 segIdx : seq.segments) {
            if (segIdx >= cage.segments.size()) { ok = false; break; }
            const auto& seg = cage.segments[segIdx];
            if (seg.a == curV) {
                loop.push_back({segIdx, false});
                curV = seg.b;
            } else if (seg.b == curV) {
                loop.push_back({segIdx, true});
                curV = seg.a;
            } else {
                ok = false;
                break;
            }
        }
        if (ok && curV == firstV && loop.size() >= 2) {
            cell.loops.push_back(std::move(loop));
            cells.push_back(std::move(cell));
        }
    }
    if (!cells.empty()) {
        // Closed source sequences describe their perimeter, not the current
        // filled partition. Resolve new graph chords without persisting a fill
        // list into cages that did not have explicit cells.
        std::vector<bool> boundary(cage.segments.size(), false);
        std::vector<bool> boundaryVertex(cage.vertices.size(), false);
        for (const auto& cell : cells) for (const auto& loop : cell.loops)
            for (auto ref : loop) {
                boundary[ref.edge] = true;
                boundaryVertex[cellEdgeStart(cage, ref)] = true;
            }
        std::vector<std::vector<u32>> links(cage.vertices.size());
        for (u32 si = 0; si < cage.segments.size(); ++si) {
            if (boundary[si]) continue;
            const auto& edge = cage.segments[si];
            if (edge.a >= links.size() || edge.b >= links.size() || edge.a == edge.b) continue;
            links[edge.a].push_back(si);
            links[edge.b].push_back(si);
        }
        // A later cut can split an earlier chord at an interior vertex. Trace
        // whole graph paths to the current boundary, so both that case and
        // authored polyline bends partition the surface without lost cells.
        bool progress = true;
        std::vector<u32> parent(links.size()), incoming(links.size()), visited(links.size(), 0);
        std::vector<u32> queue;
        u32 visit = 0;
        while (progress) {
            progress = false;
            for (u32 si = 0; si < cage.segments.size(); ++si) {
                if (boundary[si]) continue;
                const auto& edge = cage.segments[si];
                if (edge.a >= links.size() || edge.b >= links.size()) continue;
                if (!boundaryVertex[edge.a] && !boundaryVertex[edge.b]) continue;
                const u32 first = boundaryVertex[edge.a] ? edge.a : edge.b;
                const u32 next = edge.a == first ? edge.b : edge.a;
                if (++visit == 0) { std::fill(visited.begin(), visited.end(), 0); ++visit; }
                queue.clear();
                queue.push_back(next);
                parent[first] = first;
                parent[next] = first;
                visited[first] = visited[next] = visit;
                incoming[next] = si;
                bool inserted = false;
                for (size_t qi = 0; qi < queue.size() && !inserted; ++qi) {
                    const u32 vertex = queue[qi];
                    if (boundaryVertex[vertex]) {
                        CellLoop path;
                        for (u32 v = vertex; v != first; v = parent[v]) {
                            const u32 e = incoming[v];
                            path.push_back({e, cage.segments[e].a != parent[v]});
                        }
                        std::reverse(path.begin(), path.end());
                        inserted = insertSplineCellPath(cage, cells, path);
                        if (inserted) for (auto ref : path) {
                            boundary[ref.edge] = true;
                            boundaryVertex[cage.segments[ref.edge].a] = true;
                            boundaryVertex[cage.segments[ref.edge].b] = true;
                        }
                        continue;
                    }
                    for (u32 e : links[vertex]) {
                        if (boundary[e]) continue;
                        const auto& s = cage.segments[e];
                        const u32 other = s.a == vertex ? s.b : s.a;
                        if (visited[other] == visit) continue;
                        visited[other] = visit;
                        parent[other] = vertex;
                        incoming[other] = e;
                        queue.push_back(other);
                    }
                }
                progress |= inserted;
            }
        }
        return cells;
    }
    if (cage.vertices.empty() || cage.segments.empty()) return cells;

    // Build adjacency list: vertex -> [(neighborVertex, segIndex, reversed)]
    struct Adj { u32 to; u32 seg; bool rev; };
    const size_t vc = cage.vertices.size();
    const size_t sc = cage.segments.size();
    std::vector<std::vector<Adj>> adj(vc);
    for (u32 i = 0; i < sc; ++i) {
        const auto& s = cage.segments[i];
        if (s.a < vc && s.b < vc && s.a != s.b) {
            adj[s.a].push_back({s.b, i, false});
            adj[s.b].push_back({s.a, i, true});
        }
    }

    // Enumerate simple cycles of length 2..5 through each segment, deduplicated by sorted segment set
    std::unordered_map<std::string, std::vector<SplineCellEdgeRef>> uniqueCycles;
    std::vector<u32> pathVerts;
    std::vector<SplineCellEdgeRef> pathEdges;
    auto dfsCycle = [&](auto& self, u32 startSeg, u32 startV, u32 targetV, u32 curV, u32 maxDepth) -> void {
        if (curV == targetV && pathEdges.size() >= 2) {
            // Canonical sorted segment key
            std::vector<u32> segIds;
            segIds.reserve(pathEdges.size());
            for (const auto& e : pathEdges) segIds.push_back(e.edge);
            std::sort(segIds.begin(), segIds.end());
            std::string key;
            for (u32 id : segIds) { key += std::to_string(id); key.push_back(','); }
            if (uniqueCycles.find(key) == uniqueCycles.end()) {
                uniqueCycles.emplace(std::move(key), pathEdges);
            }
            return;
        }
        if (pathEdges.size() >= maxDepth) return;
        for (const Adj& a : adj[curV]) {
            if (a.seg < startSeg) continue; // Only find cycles whose minimum edge index is startSeg
            if (a.seg == startSeg) continue;
            if (a.to != targetV && std::find(pathVerts.begin(), pathVerts.end(), a.to) != pathVerts.end()) continue;
            pathVerts.push_back(a.to);
            pathEdges.push_back({a.seg, a.rev});
            self(self, startSeg, startV, targetV, a.to, maxDepth);
            pathEdges.pop_back();
            pathVerts.pop_back();
        }
    };

    for (u32 maxLen : {3u, 4u, 5u}) {
        for (u32 si = 0; si < sc; ++si) {
            const auto& s = cage.segments[si];
            if (s.a >= vc || s.b >= vc || s.a == s.b) continue;
            pathVerts = {s.a, s.b};
            pathEdges = {{si, false}};
            dfsCycle(dfsCycle, si, s.a, s.a, s.b, maxLen);
        }
    }

    // Sort candidate cycles by length (shortest first) then planarity, greedily accepting manifold cycles (each edge <= 2 uses)
    struct Cand {
        std::vector<SplineCellEdgeRef> loop;
        f64 planarity = 0.0;
    };
    std::vector<Cand> cands;
    cands.reserve(uniqueCycles.size());
    for (auto& [k, loop] : uniqueCycles) {
        // Compute planarity residual (smaller is flatter)
        Vec3d centroid{};
        for (const auto& e : loop) {
            const auto& s = cage.segments[e.edge];
            const u32 v = e.reversed ? s.b : s.a;
            centroid = centroid + cage.vertices[v].pos;
        }
        centroid = centroid * (1.0 / static_cast<f64>(loop.size()));
        Vec3d n{};
        for (size_t i = 0; i < loop.size(); ++i) {
            const auto& sa = cage.segments[loop[i].edge];
            const auto& sb = cage.segments[loop[(i + 1) % loop.size()].edge];
            const Vec3d pa = cage.vertices[loop[i].reversed ? sa.b : sa.a].pos - centroid;
            const Vec3d pb = cage.vertices[loop[(i + 1) % loop.size()].reversed ? sb.b : sb.a].pos - centroid;
            n = n + cross(pa, pb);
        }
        const f64 nLen = length(n);
        f64 maxDev = 0.0;
        if (nLen > 1e-12) {
            const Vec3d nn = n * (1.0 / nLen);
            for (const auto& e : loop) {
                const auto& s = cage.segments[e.edge];
                const Vec3d p = cage.vertices[e.reversed ? s.b : s.a].pos - centroid;
                maxDev = std::max(maxDev, std::abs(dot(p, nn)));
            }
        } else {
            maxDev = 1e9;
        }
        cands.push_back({std::move(loop), maxDev});
    }
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
        if (a.loop.size() != b.loop.size()) return a.loop.size() < b.loop.size();
        return a.planarity < b.planarity;
    });

    std::vector<u32> edgeUse(sc, 0);
    for (auto& c : cands) {
        bool canUse = true;
        for (const auto& e : c.loop) {
            if (edgeUse[e.edge] >= 2u) { canUse = false; break; }
        }
        if (!canUse) continue;
        for (const auto& e : c.loop) edgeUse[e.edge]++;
        SplineCell cell{};
        cell.loops.push_back(std::move(c.loop));
        cells.push_back(std::move(cell));
    }
    return cells;
}

std::string buildCellEdgeKey(const SplineCageData& cage, const SplineCell& cell) {
    std::vector<std::string> ids;
    for (const auto& loop : cell.loops) {
        for (const auto& r : loop) {
            if (r.edge < cage.segments.size()) ids.push_back(cage.segments[r.edge].id);
        }
    }
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    std::string key;
    for (size_t i = 0; i < ids.size(); ++i) {
        if (i > 0) key.push_back('|');
        key += ids[i];
    }
    return key;
}

} // namespace

const char* splineShapeTypeName(SplineShapeType type) {
    const u8 idx = static_cast<u8>(type);
    return idx < static_cast<u8>(SplineShapeType::Count) ? kShapeNames[idx] : "unknown";
}

std::optional<f64> SplineAuthoringBlob::findNumberParam(std::string_view key) const {
    for (const auto& p : params) {
        if (p.key == key && std::holds_alternative<f64>(p.value)) return std::get<f64>(p.value);
    }
    return std::nullopt;
}

std::optional<bool> SplineAuthoringBlob::findBoolParam(std::string_view key) const {
    for (const auto& p : params) {
        if (p.key == key && std::holds_alternative<bool>(p.value)) return std::get<bool>(p.value);
    }
    return std::nullopt;
}

std::optional<std::string> SplineAuthoringBlob::findStringParam(std::string_view key) const {
    for (const auto& p : params) {
        if (p.key == key && std::holds_alternative<std::string>(p.value)) return std::get<std::string>(p.value);
    }
    return std::nullopt;
}

bool decodeSplineBlob(std::span<const u8> bytes, SplineAuthoringBlob& out, std::string* outError) {
    out = SplineAuthoringBlob{};
    ByteReader br{bytes.data(), bytes.size(), 0};

    u32 magic = 0;
    u8 typeRaw = 0;
    u16 paramCount = 0;
    if (!br.readU32(magic) || magic != kSplineBlobMagic) {
        if (outError) *outError = "Unsupported spline blob magic (expected SPL1)";
        return false;
    }
    if (!br.readU8(typeRaw) || typeRaw >= static_cast<u8>(SplineShapeType::Count)) {
        if (outError) *outError = "Unknown spline shape type";
        return false;
    }
    out.type = static_cast<SplineShapeType>(typeRaw);

    if (!br.readU16(paramCount) || paramCount > 256) {
        if (outError) *outError = "Invalid spline parameter count";
        return false;
    }
    out.params.reserve(paramCount);
    for (u16 i = 0; i < paramCount; ++i) {
        std::string key;
        u8 kind = 0;
        if (!br.readString(key) || !br.readU8(kind)) {
            if (outError) *outError = "Truncated spline parameter";
            return false;
        }
        SplineParamEntry entry{};
        entry.key = std::move(key);
        if (kind == 0) {
            f64 num = 0.0;
            if (!br.readF64(num)) return false;
            entry.value = num;
        } else if (kind == 1) {
            std::string str;
            if (!br.readString(str)) return false;
            entry.value = std::move(str);
        } else if (kind == 2) {
            bool b = false;
            if (!br.readBool(b)) return false;
            entry.value = b;
        } else {
            if (outError) *outError = "Invalid spline parameter kind";
            return false;
        }
        out.params.push_back(std::move(entry));
    }

    bool hasData = false;
    if (!br.readBool(hasData)) {
        if (outError) *outError = "Truncated spline data flag";
        return false;
    }
    if (!hasData) return true;

    SplineCageData cage{};
    if (!br.readU16(cage.version) || !br.readU32(cage.nextId) || !br.readF64(cage.approxAngle)) {
        if (outError) *outError = "Truncated spline cage header";
        return false;
    }

    auto readCount = [&](u32& cnt) -> bool {
        return br.readU32(cnt) && cnt <= 1000000u;
    };

    u32 vertCount = 0;
    if (!readCount(vertCount)) return false;
    cage.vertices.resize(vertCount);
    for (u32 i = 0; i < vertCount; ++i) {
        if (!br.readString(cage.vertices[i].id) || !br.readVec3d(cage.vertices[i].pos)) {
            if (outError) *outError = "Truncated spline vertex";
            return false;
        }
    }

    u32 segCount = 0;
    if (!readCount(segCount)) return false;
    cage.segments.resize(segCount);
    for (u32 i = 0; i < segCount; ++i) {
        auto& s = cage.segments[i];
        u8 flags = 0;
        if (!br.readString(s.id) || !br.readU32(s.a) || !br.readU32(s.b) ||
            !br.readVec3d(s.ha) || !br.readVec3d(s.hb) || !br.readString(s.sequence) || !br.readU8(flags)) {
            if (outError) *outError = "Truncated spline segment";
            return false;
        }
        if (s.a >= vertCount || s.b >= vertCount || s.a == s.b || flags > 31u) {
            if (outError) *outError = "Invalid spline segment";
            return false;
        }
        s.hasSoft     = (flags & 1u) != 0;
        s.soft        = (flags & 2u) != 0;
        s.hasBoundary = (flags & 4u) != 0;
        s.boundary    = (flags & 8u) != 0;
        if (flags & 16u) {
            f64 ang = 0.0;
            if (!br.readF64(ang)) return false;
            s.approxAngle = ang;
        }
    }

    u32 seqCount = 0;
    if (!readCount(seqCount)) return false;
    cage.sequences.resize(seqCount);
    for (u32 i = 0; i < seqCount; ++i) {
        auto& q = cage.sequences[i];
        u32 refCount = 0;
        if (!br.readString(q.id) || !br.readBool(q.closed) || !br.readU32(q.first) || !readCount(refCount)) {
            if (outError) *outError = "Truncated spline sequence";
            return false;
        }
        if (q.first != kInvalidU32 && q.first >= vertCount) return false;
        q.segments.resize(refCount);
        for (u32 j = 0; j < refCount; ++j) {
            if (!br.readU32(q.segments[j]) || q.segments[j] >= segCount) return false;
        }
    }

    u32 fhCount = 0;
    if (!readCount(fhCount)) return false;
    cage.freeHandles.resize(fhCount);
    for (u32 i = 0; i < fhCount; ++i) {
        auto& fh = cage.freeHandles[i];
        if (!br.readU32(fh.vertex) || fh.vertex >= vertCount || !br.readVec3d(fh.in) || !br.readVec3d(fh.out)) {
            if (outError) *outError = "Truncated spline free handle";
            return false;
        }
    }

    if (cage.version >= 4) {
        u32 cellCount = 0;
        if (!readCount(cellCount)) return false;
        cage.sourceCells.resize(cellCount);
        for (u32 i = 0; i < cellCount; ++i) {
            u32 loopCount = 0;
            if (!readCount(loopCount)) return false;
            cage.sourceCells[i].loops.resize(loopCount);
            for (u32 j = 0; j < loopCount; ++j) {
                u32 refCount = 0;
                if (!readCount(refCount)) return false;
                auto& loop = cage.sourceCells[i].loops[j];
                loop.resize(refCount);
                for (u32 k = 0; k < refCount; ++k) {
                    if (!br.readU32(loop[k].edge) || loop[k].edge >= segCount || !br.readBool(loop[k].reversed)) {
                        if (outError) *outError = "Truncated spline v4 sourceCell";
                        return false;
                    }
                }
            }
        }
    } else if (cage.version >= 3) {
        // v3 stored vertex-ID loops; map pairs to segments
        std::unordered_map<u64, u32> pairToSeg;
        for (u32 s = 0; s < segCount; ++s) {
            const u32 a = std::min(cage.segments[s].a, cage.segments[s].b);
            const u32 b = std::max(cage.segments[s].a, cage.segments[s].b);
            pairToSeg[(static_cast<u64>(a) << 32) | b] = s;
        }
        u32 cellCount = 0;
        if (!readCount(cellCount)) return false;
        for (u32 i = 0; i < cellCount; ++i) {
            u32 vCnt = 0;
            if (!readCount(vCnt) || vCnt < 3) return false;
            std::vector<u32> verts(vCnt);
            for (u32 j = 0; j < vCnt; ++j) {
                if (!br.readU32(verts[j]) || verts[j] >= vertCount) return false;
            }
            SplineCell cell{};
            std::vector<SplineCellEdgeRef> loop;
            loop.reserve(vCnt);
            for (u32 j = 0; j < vCnt; ++j) {
                const u32 va = verts[j];
                const u32 vb = verts[(j + 1) % vCnt];
                const u64 key = (static_cast<u64>(std::min(va, vb)) << 32) | std::max(va, vb);
                auto it = pairToSeg.find(key);
                if (it == pairToSeg.end()) return false;
                const u32 segIdx = it->second;
                const bool rev = (cage.segments[segIdx].a != va);
                loop.push_back({segIdx, rev});
            }
            cell.loops.push_back(std::move(loop));
            cage.sourceCells.push_back(std::move(cell));
        }
    }

    out.data = std::move(cage);
    return true;
}

bool encodeSplineBlob(const SplineAuthoringBlob& blob, std::vector<u8>& outBytes, std::string* outError) {
    outBytes.clear();
    ByteWriter bw{outBytes};
    bw.writeU32(kSplineBlobMagic);
    bw.writeU8(static_cast<u8>(blob.type));
    if (blob.params.size() > 256) {
        if (outError) *outError = "Too many spline parameters";
        return false;
    }
    bw.writeU16(static_cast<u16>(blob.params.size()));
    for (const auto& p : blob.params) {
        if (!bw.writeString(p.key)) return false;
        if (std::holds_alternative<f64>(p.value)) {
            const f64 v = std::get<f64>(p.value);
            if (!std::isfinite(v)) return false;
            bw.writeU8(0);
            bw.writeF64(v);
        } else if (std::holds_alternative<std::string>(p.value)) {
            bw.writeU8(1);
            if (!bw.writeString(std::get<std::string>(p.value))) return false;
        } else {
            bw.writeU8(2);
            bw.writeU8(std::get<bool>(p.value) ? 1u : 0u);
        }
    }

    if (!blob.data.has_value()) {
        bw.writeU8(0);
        return true;
    }
    bw.writeU8(1);
    SplineCageData d = *blob.data;

    // Canonical Web FrameSpline.decodeShape contract (index.html:23137-23140, BUG-P020):
    // - Every vertex & segment must have a unique non-empty id;
    // - Every segment must belong to exactly one valid sequence with matching seg.sequence == q.id,
    //   contiguous chain (prev.b == next.a), q.first == seg[0].a, and (closed => last.b == q.first).
    {
        std::unordered_set<std::string> seenV, seenS, seenQ;
        for (size_t i = 0; i < d.vertices.size(); ++i) {
            if (d.vertices[i].id.empty() || seenV.contains(d.vertices[i].id)) {
                d.vertices[i].id = "v" + std::to_string(i + 1u);
                while (seenV.contains(d.vertices[i].id)) d.vertices[i].id += "_";
            }
            seenV.insert(d.vertices[i].id);
        }
        for (size_t i = 0; i < d.segments.size(); ++i) {
            if (d.segments[i].id.empty() || seenS.contains(d.segments[i].id)) {
                d.segments[i].id = "s" + std::to_string(i + 1u);
                while (seenS.contains(d.segments[i].id)) d.segments[i].id += "_";
            }
            seenS.insert(d.segments[i].id);
        }

        std::vector<u8> owned(d.segments.size(), 0u);
        std::vector<SplineSequence> validSeqs;
        validSeqs.reserve(d.sequences.size());
        for (const auto& q : d.sequences) {
            if (q.segments.empty() || q.id.empty() || seenQ.contains(q.id)) continue;
            bool ok = true;
            u32 prevB = kInvalidU32;
            std::vector<u32> tmpUsed;
            for (u32 si : q.segments) {
                if (si >= d.segments.size() || owned[si]) { ok = false; break; }
                const auto& s = d.segments[si];
                if (s.a >= d.vertices.size() || s.b >= d.vertices.size() || s.a == s.b) { ok = false; break; }
                if (s.sequence != q.id) { ok = false; break; }
                if (prevB != kInvalidU32 && prevB != s.a) { ok = false; break; }
                prevB = s.b;
                tmpUsed.push_back(si);
            }
            if (!ok) continue;
            const u32 firstV = d.segments[q.segments.front()].a;
            if (q.first != firstV) continue;
            if (q.closed && prevB != firstV) continue;
            seenQ.insert(q.id);
            for (u32 si : tmpUsed) owned[si] = 1u;
            validSeqs.push_back(q);
        }
        // Synthesize canonical sequences for any unowned segments (e.g. DXF/SVG/procedural cages).
        u32 nextSeqIdx = 1u;
        for (u32 i = 0; i < static_cast<u32>(d.segments.size()); ++i) {
            if (owned[i]) continue;
            if (d.segments[i].a >= d.vertices.size() || d.segments[i].b >= d.vertices.size() ||
                d.segments[i].a == d.segments[i].b) continue;
            std::string qid = "q" + std::to_string(nextSeqIdx++);
            while (seenQ.contains(qid)) qid = "q" + std::to_string(nextSeqIdx++);
            seenQ.insert(qid);
            SplineSequence sq{};
            sq.id    = qid;
            sq.first = d.segments[i].a;
            u32 cur  = i;
            u32 endV = d.segments[i].b;
            for (;;) {
                owned[cur] = 1u;
                d.segments[cur].sequence = qid;
                sq.segments.push_back(cur);
                endV = d.segments[cur].b;
                if (endV == sq.first) { sq.closed = true; break; }
                u32 nextSeg = kInvalidU32;
                for (u32 j = cur + 1u; j < static_cast<u32>(d.segments.size()); ++j) {
                    if (!owned[j] && d.segments[j].a == endV && d.segments[j].a != d.segments[j].b) {
                        nextSeg = j;
                        break;
                    }
                }
                if (nextSeg == kInvalidU32) break;
                cur = nextSeg;
            }
            validSeqs.push_back(std::move(sq));
        }
        d.sequences = std::move(validSeqs);
        if (d.nextId == 0u) d.nextId = static_cast<u32>(d.vertices.size() + d.segments.size() + d.sequences.size() + 1u);
    }

    const u16 ver = (!d.sourceCells.empty() || d.version >= 3) ? 4u : (d.version ? d.version : 2u);
    bw.writeU16(ver);
    bw.writeU32(d.nextId);
    bw.writeF64(d.approxAngle);

    bw.writeU32(static_cast<u32>(d.vertices.size()));
    for (const auto& v : d.vertices) {
        if (!bw.writeString(v.id) || !bw.writeVec3d(v.pos)) return false;
    }
    bw.writeU32(static_cast<u32>(d.segments.size()));
    for (const auto& s : d.segments) {
        if (!bw.writeString(s.id)) return false;
        bw.writeU32(s.a);
        bw.writeU32(s.b);
        if (!bw.writeVec3d(s.ha) || !bw.writeVec3d(s.hb) || !bw.writeString(s.sequence)) return false;
        u8 flags = 0;
        if (s.hasSoft)     flags |= static_cast<u8>(1u | (s.soft ? 2u : 0u));
        if (s.hasBoundary) flags |= static_cast<u8>(4u | (s.boundary ? 8u : 0u));
        if (s.approxAngle.has_value()) flags |= 16u;
        bw.writeU8(flags);
        if (s.approxAngle.has_value()) bw.writeF64(*s.approxAngle);
    }
    bw.writeU32(static_cast<u32>(d.sequences.size()));
    for (const auto& q : d.sequences) {
        if (!bw.writeString(q.id)) return false;
        bw.writeU8(q.closed ? 1u : 0u);
        bw.writeU32(q.first);
        bw.writeU32(static_cast<u32>(q.segments.size()));
        for (u32 si : q.segments) bw.writeU32(si);
    }
    bw.writeU32(static_cast<u32>(d.freeHandles.size()));
    for (const auto& fh : d.freeHandles) {
        bw.writeU32(fh.vertex);
        if (!bw.writeVec3d(fh.in) || !bw.writeVec3d(fh.out)) return false;
    }
    if (ver >= 4) {
        bw.writeU32(static_cast<u32>(d.sourceCells.size()));
        for (const auto& cell : d.sourceCells) {
            bw.writeU32(static_cast<u32>(cell.loops.size()));
            for (const auto& loop : cell.loops) {
                bw.writeU32(static_cast<u32>(loop.size()));
                for (const auto& ref : loop) {
                    bw.writeU32(ref.edge);
                    bw.writeU8(ref.reversed ? 1u : 0u);
                }
            }
        }
    }
    return true;
}

u32 clampSplinePatchSubdiv(u32 requestedSubdiv, size_t cellCount) {
    u32 n = std::clamp<u32>(requestedSubdiv, 1u, kFastPatchMaxSubdiv);
    if (cellCount > 0) {
        const u64 maxPerCell = std::max<u64>(1ull, kFastPatchMaxQuads / static_cast<u64>(cellCount));
        const u32 capN = static_cast<u32>(std::floor(std::sqrt(static_cast<f64>(maxPerCell))));
        n = std::min<u32>(n, std::max<u32>(1u, capN));
    }
    return n;
}

std::vector<u32> splinePatchLodChain(u32 fullSubdiv) {
    const u32 fullN = std::clamp(fullSubdiv, 1u, kFastPatchMaxSubdiv);
    std::vector<u32> out{fullN};
    const u32 cands[3] = {
        std::max(1u, static_cast<u32>(std::lround(static_cast<f64>(fullN) * 0.5))),
        std::max(1u, static_cast<u32>(std::lround(static_cast<f64>(fullN) * 0.25))),
        1u
    };
    for (u32 c : cands) {
        if (c < fullN && std::find(out.begin(), out.end(), c) == out.end()) out.push_back(c);
    }
    return out;
}

u32 computeAutoLodSubdiv(u32 fullSubdiv, f32 projectedDiameterPx) {
    const auto chain = splinePatchLodChain(fullSubdiv);
    if (chain.empty()) return 1u;
    if (projectedDiameterPx >= 320.0f) return chain[0];
    if (projectedDiameterPx >= 140.0f) return chain[std::min<size_t>(1, chain.size() - 1)];
    if (projectedDiameterPx >= 50.0f)  return chain[std::min<size_t>(2, chain.size() - 1)];
    return chain.back();
}

std::vector<SplineCell> resolveSplineCells(const SplineCageData& cage) {
    return !cage.sourceCells.empty() ? cage.sourceCells : resolveFallbackCells(cage);
}

namespace {

bool insertSplineCellPath(const SplineCageData& cage, std::vector<SplineCell>& cells,
                          std::span<const SplineCellEdgeRef> path) {
    if (path.empty()) return false;
    std::unordered_set<u32> pathEdges;
    u32 start = kInvalidU32, end = kInvalidU32;
    for (auto ref : path) {
        if (ref.edge >= cage.segments.size() || !pathEdges.insert(ref.edge).second) return false;
        const auto& edge = cage.segments[ref.edge];
        if (edge.a >= cage.vertices.size() || edge.b >= cage.vertices.size()) return false;
        const u32 a = ref.reversed ? edge.b : edge.a;
        const u32 b = ref.reversed ? edge.a : edge.b;
        if (start == kInvalidU32) start = a;
        else if (a != end) return false;
        end = b;
    }
    if (start == end) return false;
    CellLoop reversedPath;
    reversedPath.reserve(path.size());
    for (auto it = path.rbegin(); it != path.rend(); ++it) reversedPath.push_back({it->edge, !it->reversed});
    for (size_t ci = 0; ci < cells.size(); ++ci) {
        const auto& cell = cells[ci];
        if (cell.loops.empty() || cell.loops[0].empty()) continue;
        size_t la = cell.loops.size(), lb = cell.loops.size(), ia = 0, ib = 0;
        bool used = false;
        for (size_t li = 0; li < cell.loops.size(); ++li) {
            for (size_t k = 0; k < cell.loops[li].size(); ++k) {
                const auto ref = cell.loops[li][k];
                if (ref.edge >= cage.segments.size()) { used = true; break; }
                used |= pathEdges.contains(ref.edge);
                const u32 vertex = cellEdgeStart(cage, ref);
                if (vertex == start) { la = li; ia = k; }
                if (vertex == end) { lb = li; ib = k; }
            }
        }
        if (used || la == cell.loops.size() || lb == cell.loops.size()) continue;
        const int axis = cellProjectionAxis(cage, cell.loops[0]);
        bool inside = true;
        for (auto ref : path) {
            const Vec3d midpoint = cellCurvePoint(cage, ref, 0.5);
            inside &= cellLoopContains(cage, cell.loops[0], midpoint, axis);
            for (size_t li = 1; li < cell.loops.size(); ++li)
                inside &= !cellLoopContains(cage, cell.loops[li], midpoint, axis);
            if (!inside) break;
            for (const auto& loop : cell.loops) for (auto boundary : loop)
                inside &= !cellCurvesIntersect(cage, ref.edge, boundary.edge, axis);
            if (!inside) break;
        }
        if (!inside) continue;

        if (la != lb) {
            // A cut from outer boundary to a hole opens that hole into the
            // same oriented boundary. A later chord can split this weakly
            // simple loop into the two real filled regions.
            const bool reversed = la > lb;
            if (reversed) { std::swap(la, lb); std::swap(ia, ib); }
            CellLoop joined = cellLoopPath(cell.loops[la], ia, ia);
            const auto forward = reversed ? std::span<const SplineCellEdgeRef>(reversedPath) : path;
            const auto backward = reversed ? path : std::span<const SplineCellEdgeRef>(reversedPath);
            joined.insert(joined.end(), forward.begin(), forward.end());
            const auto inner = cellLoopPath(cell.loops[lb], ib, ib);
            joined.insert(joined.end(), inner.begin(), inner.end());
            joined.insert(joined.end(), backward.begin(), backward.end());
            SplineCell replacement = cell;
            replacement.loops[la] = std::move(joined);
            replacement.loops.erase(replacement.loops.begin() + static_cast<ptrdiff_t>(lb));
            cells[ci] = std::move(replacement);
            return true;
        }
        if (ia == ib) continue;
        SplineCell left, right;
        left.loops.push_back(cellLoopPath(cell.loops[la], ia, ib));
        left.loops[0].insert(left.loops[0].end(), reversedPath.begin(), reversedPath.end());
        right.loops.push_back(cellLoopPath(cell.loops[la], ib, ia));
        right.loops[0].insert(right.loops[0].end(), path.begin(), path.end());
        if (la != 0) {
            // A path across the mouth of a concave hole separates a material
            // pocket. The opposite-wound loop remains a hole of the main cell.
            const f64 outerArea = cellLoopSignedArea(cage, cell.loops[0], axis);
            const bool leftOuter = cellLoopSignedArea(cage, left.loops[0], axis) * outerArea > 0.0;
            const bool rightOuter = cellLoopSignedArea(cage, right.loops[0], axis) * outerArea > 0.0;
            if (leftOuter == rightOuter) continue;
            if (!leftOuter) std::swap(left, right);
            SplineCell main;
            main.loops.push_back(cell.loops[0]);
            for (size_t li = 1; li < cell.loops.size(); ++li) {
                if (li == la) { main.loops.push_back(std::move(right.loops[0])); continue; }
                if (cell.loops[li].empty()) continue;
                const Vec3d sample = cellCurvePoint(cage, cell.loops[li][0], 0.5);
                auto& target = cellLoopContains(cage, left.loops[0], sample, axis) ? left : main;
                target.loops.push_back(cell.loops[li]);
            }
            cells[ci] = std::move(main);
            cells.push_back(std::move(left));
            return true;
        }
        for (size_t li = 1; li < cell.loops.size(); ++li) {
            if (cell.loops[li].empty()) continue;
            const Vec3d sample = cellCurvePoint(cage, cell.loops[li][0], 0.5);
            auto& target = cellLoopContains(cage, left.loops[0], sample, axis) ? left : right;
            target.loops.push_back(cell.loops[li]);
        }
        cells[ci] = std::move(left);
        cells.push_back(std::move(right));
        return true;
    }
    return false;
}

} // namespace

bool insertSplineCellChord(const SplineCageData& cage, std::vector<SplineCell>& cells, u32 segment) {
    const SplineCellEdgeRef ref{segment, false};
    return insertSplineCellPath(cage, cells, std::span<const SplineCellEdgeRef>(&ref, 1));
}

namespace {

inline void loadOrientedEdgeCP(const SplineCageData& cage, SplineCellEdgeRef ref, Vec3f out[4]) {
    const auto& seg = cage.segments[std::min<u32>(ref.edge, static_cast<u32>(cage.segments.size() - 1))];
    const Vec3f pa{static_cast<f32>(cage.vertices[seg.a].pos.x), static_cast<f32>(cage.vertices[seg.a].pos.y), static_cast<f32>(cage.vertices[seg.a].pos.z)};
    const Vec3f pb{static_cast<f32>(cage.vertices[seg.b].pos.x), static_cast<f32>(cage.vertices[seg.b].pos.y), static_cast<f32>(cage.vertices[seg.b].pos.z)};
    const Vec3f ha{static_cast<f32>(seg.ha.x), static_cast<f32>(seg.ha.y), static_cast<f32>(seg.ha.z)};
    const Vec3f hb{static_cast<f32>(seg.hb.x), static_cast<f32>(seg.hb.y), static_cast<f32>(seg.hb.z)};
    const f32 ch = length(pb - pa);
    const bool straight = (ch > 1e-12f && length(ha) <= 1e-6f * ch && length(hb) <= 1e-6f * ch);
    const Vec3f p1 = straight ? mix3(pa, pb, 1.0f / 3.0f) : (pa + ha);
    const Vec3f p2 = straight ? mix3(pa, pb, 2.0f / 3.0f) : (pb + hb);
    if (ref.reversed) {
        out[0] = pb; out[1] = p2; out[2] = p1; out[3] = pa;
    } else {
        out[0] = pa; out[1] = p1; out[2] = p2; out[3] = pb;
    }
}

SurfSample evalOrgQuadCpu(const Vec3f c0[4], const Vec3f c1[4], const Vec3f c2[4], const Vec3f c3[4], f32 uIn, f32 vIn, f32 flipSign) {
    const Vec3f refP = c0[0];
    const Vec3f p00{0, 0, 0};
    const Vec3f p10 = c0[1] - refP, p20 = c0[2] - refP, p30 = c0[3] - refP;
    const Vec3f p31 = c1[1] - refP, p32 = c1[2] - refP, p33 = c1[3] - refP;
    const Vec3f p23 = c2[1] - refP, p13 = c2[2] - refP, p03 = c2[3] - refP;
    const Vec3f p02 = c3[1] - refP, p01 = c3[2] - refP;
    const Vec3f p11 = p10 + p01 - p00;
    const Vec3f p21 = p20 + p31 - p30;
    const Vec3f p12 = p13 + p02 - p03;
    const Vec3f p22 = p23 + p32 - p33;

    const f32 u = std::clamp(uIn, 0.0f, 1.0f);
    const f32 v = std::clamp(vIn, 0.0f, 1.0f);
    const f32 mu = 1.0f - u, mv = 1.0f - v;
    const f32 bu0 = mu * mu * mu, bu1 = 3.0f * mu * mu * u, bu2 = 3.0f * mu * u * u, bu3 = u * u * u;
    const f32 dbu0 = -3.0f * mu * mu, dbu1 = 3.0f * mu * (1.0f - 3.0f * u), dbu2 = 3.0f * u * (2.0f - 3.0f * u), dbu3 = 3.0f * u * u;
    const f32 bv0 = mv * mv * mv, bv1 = 3.0f * mv * mv * v, bv2 = 3.0f * mv * v * v, bv3 = v * v * v;
    const f32 dbv0 = -3.0f * mv * mv, dbv1 = 3.0f * mv * (1.0f - 3.0f * v), dbv2 = 3.0f * v * (2.0f - 3.0f * v), dbv3 = 3.0f * v * v;

    const Vec3f r0 = p00 * bu0 + p10 * bu1 + p20 * bu2 + p30 * bu3;
    const Vec3f r1 = p01 * bu0 + p11 * bu1 + p21 * bu2 + p31 * bu3;
    const Vec3f r2 = p02 * bu0 + p12 * bu1 + p22 * bu2 + p32 * bu3;
    const Vec3f r3 = p03 * bu0 + p13 * bu1 + p23 * bu2 + p33 * bu3;
    const Vec3f pos = refP + r0 * bv0 + r1 * bv1 + r2 * bv2 + r3 * bv3;

    const Vec3f dr0 = p00 * dbu0 + p10 * dbu1 + p20 * dbu2 + p30 * dbu3;
    const Vec3f dr1 = p01 * dbu0 + p11 * dbu1 + p21 * dbu2 + p31 * dbu3;
    const Vec3f dr2 = p02 * dbu0 + p12 * dbu1 + p22 * dbu2 + p32 * dbu3;
    const Vec3f dr3 = p03 * dbu0 + p13 * dbu1 + p23 * dbu2 + p33 * dbu3;
    Vec3f du = dr0 * bv0 + dr1 * bv1 + dr2 * bv2 + dr3 * bv3;
    Vec3f dv = r0 * dbv0 + r1 * dbv1 + r2 * dbv2 + r3 * dbv3;
    Vec3f rawN = cross(du, dv);
    if (dot(rawN, rawN) < 1e-18f) {
        const f32 uc = std::clamp(u, 1e-3f, 1.0f - 1e-3f), vc = std::clamp(v, 1e-3f, 1.0f - 1e-3f);
        const f32 mcu = 1.0f - uc, mcv = 1.0f - vc;
        const f32 cbu0 = mcu * mcu * mcu, cbu1 = 3.0f * mcu * mcu * uc, cbu2 = 3.0f * mcu * uc * uc, cbu3 = uc * uc * uc;
        const f32 cdbu0 = -3.0f * mcu * mcu, cdbu1 = 3.0f * mcu * (1.0f - 3.0f * uc), cdbu2 = 3.0f * uc * (2.0f - 3.0f * uc), cdbu3 = 3.0f * uc * uc;
        const f32 cbv0 = mcv * mcv * mcv, cbv1 = 3.0f * mcv * mcv * vc, cbv2 = 3.0f * mcv * vc * vc, cbv3 = vc * vc * vc;
        const f32 cdbv0 = -3.0f * mcv * mcv, cdbv1 = 3.0f * mcv * (1.0f - 3.0f * vc), cdbv2 = 3.0f * vc * (2.0f - 3.0f * vc), cdbv3 = 3.0f * vc * vc;
        const Vec3f cr0 = p00 * cbu0 + p10 * cbu1 + p20 * cbu2 + p30 * cbu3;
        const Vec3f cr1 = p01 * cbu0 + p11 * cbu1 + p21 * cbu2 + p31 * cbu3;
        const Vec3f cr2 = p02 * cbu0 + p12 * cbu1 + p22 * cbu2 + p32 * cbu3;
        const Vec3f cr3 = p03 * cbu0 + p13 * cbu1 + p23 * cbu2 + p33 * cbu3;
        const Vec3f cdr0 = p00 * cdbu0 + p10 * cdbu1 + p20 * cdbu2 + p30 * cdbu3;
        const Vec3f cdr1 = p01 * cdbu0 + p11 * cdbu1 + p21 * cdbu2 + p31 * cdbu3;
        const Vec3f cdr2 = p02 * cdbu0 + p12 * cdbu1 + p22 * cdbu2 + p32 * cdbu3;
        const Vec3f cdr3 = p03 * cdbu0 + p13 * cdbu1 + p23 * cdbu2 + p33 * cdbu3;
        rawN = cross(cdr0 * cbv0 + cdr1 * cbv1 + cdr2 * cbv2 + cdr3 * cbv3,
                     cr0 * cdbv0 + cr1 * cdbv1 + cr2 * cdbv2 + cr3 * cdbv3);
    }
    return {pos, safeNorm(rawN) * flipSign};
}

SurfSample evalOrgTriCpu(const Vec3f c0[4], const Vec3f c1[4], const Vec3f c2[4], f32 w1In, f32 w2In, f32 flipSign) {
    const Vec3f refP = c0[0];
    const Vec3f b300{0, 0, 0}, b030 = c0[3] - refP, b003 = c2[0] - refP;
    const Vec3f b210 = c0[1] - refP, b120 = c0[2] - refP;
    const Vec3f b021 = c1[1] - refP, b012 = c1[2] - refP;
    const Vec3f b102 = c2[1] - refP, b201 = c2[2] - refP;
    const Vec3f b111 = (b210 + b120 + b021 + b012 + b102 + b201) * 0.25f - (b300 + b030 + b003) * (1.0f / 6.0f);
    const f32 w1 = std::max(0.0f, w1In), w2 = std::max(0.0f, w2In), w0 = std::max(0.0f, 1.0f - w1 - w2);
    const Vec3f pos = refP
        + b300 * (w0 * w0 * w0) + b030 * (w1 * w1 * w1) + b003 * (w2 * w2 * w2)
        + (b210 * (w0 * w0 * w1) + b120 * (w0 * w1 * w1) + b021 * (w1 * w1 * w2)
           + b012 * (w1 * w2 * w2) + b102 * (w2 * w2 * w0) + b201 * (w2 * w0 * w0)) * 3.0f
        + b111 * (6.0f * w0 * w1 * w2);
    const Vec3f dp0 = (b300 * (w0 * w0) + b210 * (2.0f * w0 * w1) + b120 * (w1 * w1)
                       + b201 * (2.0f * w0 * w2) + b102 * (w2 * w2) + b111 * (2.0f * w1 * w2)) * 3.0f;
    const Vec3f dp1 = (b210 * (w0 * w0) + b120 * (2.0f * w0 * w1) + b030 * (w1 * w1)
                       + b021 * (2.0f * w1 * w2) + b012 * (w2 * w2) + b111 * (2.0f * w0 * w2)) * 3.0f;
    const Vec3f dp2 = (b201 * (w0 * w0) + b102 * (2.0f * w0 * w2) + b003 * (w2 * w2)
                       + b012 * (2.0f * w1 * w2) + b021 * (w1 * w1) + b111 * (2.0f * w0 * w1)) * 3.0f;
    Vec3f rawN = cross(dp1 - dp0, dp2 - dp0);
    if (dot(rawN, rawN) < 1e-18f) rawN = cross(b030 - b300, b003 - b300);
    return {pos, safeNorm(rawN) * flipSign};
}

SurfSample evalOrgDigonCpu(const Vec3f c0[4], const Vec3f c1[4], f32 uIn, f32 vIn, f32 flipSign) {
    const f32 u = std::clamp(uIn, 0.0f, 1.0f);
    const f32 v = std::clamp(vIn, 0.0f, 1.0f);
    // Edge 1 runs reversed from end back to start, so evaluate c1 at (1 - u)
    const Vec3f pA = bezEval(c0[0], c0[1], c0[2], c0[3], u);
    const Vec3f pB = bezEval(c1[0], c1[1], c1[2], c1[3], 1.0f - u);
    const Vec3f dA = bezDeriv(c0[0], c0[1], c0[2], c0[3], u);
    const Vec3f dB = -bezDeriv(c1[0], c1[1], c1[2], c1[3], 1.0f - u);
    const Vec3f pos = pA * (1.0f - v) + pB * v;
    const Vec3f du  = dA * (1.0f - v) + dB * v;
    const Vec3f dv  = pB - pA;
    Vec3f n = cross(du, dv) * flipSign;
    if (dot(n, n) < 1e-18f) n = Vec3f{0.0f, 1.0f, 0.0f};
    return {pos, safeNorm(n)};
}

SurfSample evalOrgPentCpu(const Vec3f ec[5][4], f32 x, f32 y, f32 flipSign) {
    // Charrot-Gregory smooth 5-sided Organic patch matching csOrganicEval in spline_rmf_ribbon.slang
    auto evalPos = [&](f32 px, f32 py) -> Vec3f {
        f32 d[5]{};
        for (int k = 0; k < 5; ++k) {
            const int nk = (k + 1) % 5;
            const f32 ex = kPentVX[nk] - kPentVX[k];
            const f32 ey = kPentVY[nk] - kPentVY[k];
            const f32 eLen = std::max(std::sqrt(ex * ex + ey * ey), 1e-6f);
            // Inward perpendicular distance from edge k
            d[k] = std::max(0.0f, (-(px - kPentVX[k]) * ey + (py - kPentVY[k]) * ex) / eLen);
        }
        Vec3f acc{0.0f, 0.0f, 0.0f};
        f32 wSum = 0.0f;
        for (int k = 0; k < 5; ++k) {
            const int prev = (k + 4) % 5;
            const int e1 = (k + 1) % 5;
            const int e2 = (k + 2) % 5;
            const int e3 = (k + 3) % 5;
            const f32 num = d[e1] * d[e2] * d[e3];
            const f32 w   = num * num;
            const f32 u   = std::clamp(d[prev] / std::max(d[prev] + d[e1], 1e-6f), 0.0f, 1.0f);
            const f32 v   = std::clamp(d[k] / std::max(d[k] + d[e2], 1e-6f), 0.0f, 1.0f);
            const Vec3f cA = bezEval(ec[k][0], ec[k][1], ec[k][2], ec[k][3], u);
            const Vec3f cB = bezEval(ec[prev][0], ec[prev][1], ec[prev][2], ec[prev][3], 1.0f - v);
            const Vec3f corner = ec[k][0];
            const Vec3f rK = cA + cB - corner;
            acc = acc + rK * w;
            wSum += w;
        }
        if (wSum > 1e-18f) return acc * (1.0f / wSum);
        Vec3f avg{0.0f, 0.0f, 0.0f};
        for (int k = 0; k < 5; ++k) avg = avg + ec[k][0];
        return avg * 0.2f;
    };
    const Vec3f p = evalPos(x, y);
    const f32 eps = 1e-3f;
    const Vec3f dpX = evalPos(x + eps, y) - evalPos(x - eps, y);
    const Vec3f dpY = evalPos(x, y + eps) - evalPos(x, y - eps);
    Vec3f n = cross(dpX, dpY) * flipSign;
    if (dot(n, n) < 1e-18f) n = Vec3f{0.0f, 1.0f, 0.0f};
    return {p, safeNorm(n)};
}

} // namespace

static bool evaluateSplinePatchInternal(const SplineCageData& cage,
                                        const SplinePatchOptions& options,
                                        const std::vector<SplineCell>& cells,
                                        std::span<const u32> subsetCellIds,
                                        CanonicalMesh& outMesh,
                                        std::string* outError) {
    outMesh = CanonicalMesh{};
    outMesh.name = "SplinePatch";
    if (cells.empty()) {
        if (outError) *outError = "SplinePatch cage contains no resolved cells";
        return false;
    }

    const u32 scaledReq = static_cast<u32>(std::max<long>(1l, std::lround(static_cast<f64>(options.subdiv) * std::clamp(options.lodScale, 0.125f, 1.0f))));
    const u32 subdiv = clampSplinePatchSubdiv(scaledReq, cells.size());
    const bool isOrganic = (options.mode == SplinePatchMode::Organic);
    const f32 lodScale = std::clamp(options.lodScale, 0.125f, 1.0f);

    // SYNC-009 CAD per-edge adaptive subdivision (straight edges -> 1, curved -> angular approx + twist)
    std::vector<u32> edgeSubdivs(cage.segments.size(), subdiv);
    if (!isOrganic && !cage.segments.empty()) {
        auto orientedCpD = [&](const SplineCellEdgeRef& ref) -> std::array<Vec3d, 4> {
            const auto& seg = cage.segments[std::min<u32>(ref.edge, static_cast<u32>(cage.segments.size() - 1))];
            const Vec3d pa = cage.vertices[seg.a].pos;
            const Vec3d pb = cage.vertices[seg.b].pos;
            const f64 ch = length(pb - pa);
            const bool st = (ch > 1e-12 && length(seg.ha) <= 1e-6 * ch && length(seg.hb) <= 1e-6 * ch);
            const Vec3d p1 = st ? (pa + (pb - pa) * (1.0 / 3.0)) : (pa + seg.ha);
            const Vec3d p2 = st ? (pa + (pb - pa) * (2.0 / 3.0)) : (pb + seg.hb);
            return ref.reversed ? std::array<Vec3d, 4>{pb, p2, p1, pa} : std::array<Vec3d, 4>{pa, p1, p2, pb};
        };
        auto evalBezD = [](const std::array<Vec3d, 4>& c, f64 t) -> Vec3d {
            const f64 s = 1.0 - t;
            return c[0] * (s * s * s) + c[1] * (3.0 * s * s * t) + c[2] * (3.0 * s * t * t) + c[3] * (t * t * t);
        };
        auto derivBezD = [](const std::array<Vec3d, 4>& c, f64 t) -> Vec3d {
            const f64 s = 1.0 - t;
            return (c[1] - c[0]) * (3.0 * s * s) + (c[2] - c[1]) * (6.0 * s * t) + (c[3] - c[2]) * (3.0 * t * t);
        };
        auto tangentBezD = [&](const std::array<Vec3d, 4>& c, f64 t) -> Vec3d {
            Vec3d d = derivBezD(c, t);
            f64 l = length(d);
            if (l > 1e-12) return d * (1.0 / l);
            d = (t < 0.5) ? (c[2] - c[0]) : (c[3] - c[1]);
            l = length(d);
            if (l > 1e-12) return d * (1.0 / l);
            d = c[3] - c[0];
            l = length(d);
            return l > 1e-12 ? d * (1.0 / l) : Vec3d{1.0, 0.0, 0.0};
        };
        auto isStraightSeg = [&](const SplineSegment& seg) -> bool {
            if (seg.a >= cage.vertices.size() || seg.b >= cage.vertices.size()) return true;
            const Vec3d d = cage.vertices[seg.b].pos - cage.vertices[seg.a].pos;
            const f64 ch = length(d);
            if (ch <= 1e-12) return true;
            const f64 tol = 1e-6 * ch;
            if (length(seg.ha) <= tol && length(seg.hb) <= tol) return true;
            const Vec3d dir = d * (1.0 / ch);
            const f64 pa = dot(seg.ha, dir);
            const f64 pb = dot(seg.hb, -dir);
            const Vec3d perpA = seg.ha - dir * pa;
            const Vec3d perpB = seg.hb + dir * pb;
            return length(perpA) <= 1e-4 * ch && length(perpB) <= 1e-4 * ch && pa >= 0.0 && pb >= 0.0;
        };
        for (u32 ei = 0; ei < static_cast<u32>(cage.segments.size()); ++ei) {
            const auto& seg = cage.segments[ei];
            if (isStraightSeg(seg)) {
                edgeSubdivs[ei] = 1u;
                continue;
            }
            const auto cp = orientedCpD({ei, false});
            Vec3d prevT = tangentBezD(cp, 0.0);
            f64 turnRad = 0.0;
            for (u32 s = 1; s <= 16u; ++s) {
                const Vec3d curT = tangentBezD(cp, static_cast<f64>(s) / 16.0);
                turnRad += std::acos(std::clamp(dot(prevT, curT), -1.0, 1.0));
                prevT = curT;
            }
            const f64 turnDeg = turnRad * (180.0 / kPiD);
            if (turnDeg < 0.5) {
                edgeSubdivs[ei] = 1u;
                continue;
            }
            const f64 angDeg = std::clamp(seg.approxAngle.value_or(cage.approxAngle > 0.0 ? cage.approxAngle : 10.0), 1.0, 90.0);
            u32 n = std::max<u32>(2u, static_cast<u32>(std::ceil(std::max(0.0, turnDeg - 0.05) / angDeg)));
            if (lodScale < 0.999f) {
                n = std::max<u32>(1u, static_cast<u32>(std::lround(static_cast<f64>(n) * static_cast<f64>(lodScale))));
            }
            edgeSubdivs[ei] = std::clamp<u32>(n, 1u, kFastPatchMaxSubdiv);
        }
        // Apply normal-twist subdivisions for non-planar 4-sided CAD cells
        for (const auto& cell : cells) {
            if (cell.loops.size() != 1 || cell.loops[0].size() != 4) continue;
            const auto& lp = cell.loops[0];
            std::vector<Vec3d> pts;
            pts.reserve(16);
            std::array<std::array<Vec3d, 4>, 4> E{};
            for (u32 k = 0; k < 4; ++k) {
                E[k] = orientedCpD(lp[k]);
                for (int q = 0; q < 4; ++q) pts.push_back(E[k][q]);
            }
            const Vec3d o = pts[0];
            f64 bestD2 = 0.0;
            Vec3d farP = pts[1];
            for (size_t i = 1; i < pts.size(); ++i) {
                const f64 d2 = dot(pts[i] - o, pts[i] - o);
                if (d2 > bestD2) { bestD2 = d2; farP = pts[i]; }
            }
            const f64 scale = std::sqrt(bestD2);
            bool planar = true;
            if (scale > 1e-12) {
                const Vec3d u = farP - o;
                Vec3d bestN{0, 0, 0};
                f64 bestN2 = 0.0;
                for (size_t i = 1; i < pts.size(); ++i) {
                    const Vec3d c = cross(u, pts[i] - o);
                    const f64 n2 = dot(c, c);
                    if (n2 > bestN2) { bestN2 = n2; bestN = c; }
                }
                if (bestN2 > 1e-24) {
                    const Vec3d n = bestN * (1.0 / std::sqrt(bestN2));
                    const f64 tol = std::max(1e-5, scale * 1e-4);
                    for (size_t i = 1; i < pts.size(); ++i) {
                        if (std::abs(dot(pts[i] - o, n)) > tol) { planar = false; break; }
                    }
                }
            }
            if (planar) continue;
            for (u32 k = 0; k < 4; ++k) {
                const u32 eid = lp[k].edge;
                if (eid >= cage.segments.size()) continue;
                const auto& cur = E[k];
                const auto& opp = E[(k + 2) & 3];
                const auto& prev = E[(k + 3) & 3];
                const auto& next = E[(k + 1) & 3];
                bool hasPrevN = false;
                Vec3d prevN{0, 0, 0};
                f64 chordTurnRad = 0.0;
                for (u32 s = 0; s <= 4; ++s) {
                    const f64 t = static_cast<f64>(s) * 0.25;
                    const Vec3d ch = evalBezD(opp, 1.0 - t) - evalBezD(cur, t);
                    const f64 chL = length(ch);
                    if (chL <= 1e-12) continue;
                    const Vec3d cr = cross(tangentBezD(cur, t), ch);
                    const f64 crL = length(cr);
                    if (crL <= 1e-4 * chL) continue;
                    const Vec3d cu = cr * (1.0 / crL);
                    if (hasPrevN) chordTurnRad += std::acos(std::clamp(dot(prevN, cu), -1.0, 1.0));
                    prevN = cu;
                    hasPrevN = true;
                }
                f64 handleTurnRad = 0.0;
                const Vec3d d0 = derivBezD(prev, 1.0);
                const Vec3d d1 = derivBezD(next, 0.0);
                const f64 d0L = length(d0), d1L = length(d1);
                if (d0L > 1e-9 && d1L > 1e-9) {
                    const Vec3d n0 = cross(tangentBezD(cur, 0.0), -d0);
                    const Vec3d n1 = cross(tangentBezD(cur, 1.0), d1);
                    const f64 n0L = length(n0), n1L = length(n1);
                    if (n0L > 1e-4 * d0L && n1L > 1e-4 * d1L) {
                        handleTurnRad = std::acos(std::clamp(dot(n0 * (1.0 / n0L), n1 * (1.0 / n1L)), -1.0, 1.0));
                    }
                }
                const f64 twistDeg = std::max(chordTurnRad, handleTurnRad) * (180.0 / kPiD);
                if (twistDeg <= 2.0) continue;
                const auto& seg = cage.segments[eid];
                const f64 angDeg = std::clamp(seg.approxAngle.value_or(cage.approxAngle > 0.0 ? cage.approxAngle : 10.0), 1.0, 90.0);
                u32 nTwist = std::max<u32>(2u, static_cast<u32>(std::ceil(std::max(0.0, twistDeg - 0.05) / angDeg)));
                if (lodScale < 0.999f) {
                    nTwist = std::max<u32>(1u, static_cast<u32>(std::lround(static_cast<f64>(nTwist) * static_cast<f64>(lodScale))));
                }
                nTwist = std::clamp<u32>(nTwist, 1u, kFastPatchMaxSubdiv);
                if (nTwist > edgeSubdivs[eid]) edgeSubdivs[eid] = nTwist;
            }
        }
        // BUG-C011: Propagate CAD edge subdivisions across coupled cell edges so adjacent cells
        // always sample any shared cage edge with identical step counts (zero T-junctions).
        for (int iter = 0; iter < 16; ++iter) {
            bool changed = false;
            for (const auto& cell : cells) {
                if (cell.loops.size() != 1) continue;
                const auto& lp = cell.loops[0];
                const size_t s = lp.size();
                if (s == 4) {
                    const u32 e0 = lp[0].edge, e1 = lp[1].edge, e2 = lp[2].edge, e3 = lp[3].edge;
                    if (e0 < edgeSubdivs.size() && e2 < edgeSubdivs.size()) {
                        const u32 m = std::max(edgeSubdivs[e0], edgeSubdivs[e2]);
                        if (edgeSubdivs[e0] < m) { edgeSubdivs[e0] = m; changed = true; }
                        if (edgeSubdivs[e2] < m) { edgeSubdivs[e2] = m; changed = true; }
                    }
                    if (e1 < edgeSubdivs.size() && e3 < edgeSubdivs.size()) {
                        const u32 m = std::max(edgeSubdivs[e1], edgeSubdivs[e3]);
                        if (edgeSubdivs[e1] < m) { edgeSubdivs[e1] = m; changed = true; }
                        if (edgeSubdivs[e3] < m) { edgeSubdivs[e3] = m; changed = true; }
                    }
                } else if (s == 2 || s == 3 || s == 5) {
                    u32 m = 1u;
                    for (const auto& r : lp) {
                        if (r.edge < edgeSubdivs.size()) m = std::max(m, edgeSubdivs[r.edge]);
                    }
                    for (const auto& r : lp) {
                        if (r.edge < edgeSubdivs.size() && edgeSubdivs[r.edge] < m) {
                            edgeSubdivs[r.edge] = m;
                            changed = true;
                        }
                    }
                }
            }
            if (!changed) break;
        }
    }
    auto edgeSub = [&](u32 eid) -> u32 {
        return (!isOrganic && eid < edgeSubdivs.size()) ? std::max<u32>(1u, edgeSubdivs[eid]) : subdiv;
    };

    // BUG-C011: Canonical edge-direction Float64->Float32 boundary evaluator so adjacent cells
    // traversing a shared cage edge in opposite directions emit bit-identical Float32 positions.
    auto evalCanonicalEdgePos = [&](const SplineCellEdgeRef& ref, u32 step, u32 totalSteps) -> Vec3f {
        if (ref.edge >= cage.segments.size()) return {};
        const auto& seg = cage.segments[ref.edge];
        if (seg.a >= cage.vertices.size() || seg.b >= cage.vertices.size()) return {};
        const u32 canonicalStep = ref.reversed ? (totalSteps - step) : step;
        if (canonicalStep == 0u) return cage.vertices[seg.a].pos.toFloat();
        if (canonicalStep >= totalSteps) return cage.vertices[seg.b].pos.toFloat();
        const Vec3d pa = cage.vertices[seg.a].pos;
        const Vec3d pb = cage.vertices[seg.b].pos;
        const f64 ch = length(pb - pa);
        const bool st = (ch > 1e-12 && length(seg.ha) <= 1e-6 * ch && length(seg.hb) <= 1e-6 * ch);
        const Vec3d p1 = st ? (pa + (pb - pa) * (1.0 / 3.0)) : (pa + seg.ha);
        const Vec3d p2 = st ? (pa + (pb - pa) * (2.0 / 3.0)) : (pb + seg.hb);
        const f64 t = static_cast<f64>(canonicalStep) / static_cast<f64>(totalSteps);
        const f64 s = 1.0 - t;
        const Vec3d p = pa * (s * s * s) + p1 * (3.0 * s * s * t) + p2 * (3.0 * s * t * t) + pb * (t * t * t);
        return p.toFloat();
    };

    const std::vector<bool> flips = computeClosedCellFlips(cage, cells);

    auto getCellUV = [&](size_t ci, const SplineCell& cell, u32 sides) -> std::vector<Vec2f> {
        if (options.patchUV) {
            if (ci < options.patchUV->byIndex.size() && options.patchUV->byIndex[ci].size() >= sides) {
                return options.patchUV->byIndex[ci];
            }
            const std::string key = buildCellEdgeKey(cage, cell);
            auto it = options.patchUV->byKey.find(key);
            if (it != options.patchUV->byKey.end() && it->second.size() >= sides) {
                return it->second;
            }
        }
        std::vector<Vec2f> def;
        def.reserve(sides);
        if (sides == 4) {
            def = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        } else if (sides == 3) {
            def = {{0, 0}, {1, 0}, {0, 1}};
        } else if (sides == 2) {
            def = {{0, 0}, {1, 0}};
        } else if (sides == 5) {
            for (int k = 0; k < 5; ++k) def.push_back({0.5f + 0.45f * kPentVX[k], 0.5f + 0.45f * kPentVY[k]});
        } else {
            for (u32 k = 0; k < sides; ++k) {
                const f32 ang = 2.0f * kPiF * static_cast<f32>(k) / static_cast<f32>(sides);
                def.push_back({0.5f + 0.45f * std::cos(ang), 0.5f + 0.45f * std::sin(ang)});
            }
        }
        return def;
    };

    auto pushVertex = [&](const SurfSample& s, Vec2f uv, bool onCageEdge) -> u32 {
        const u32 idx = static_cast<u32>(outMesh.positions.size());
        outMesh.positions.push_back(s.pos);
        outMesh.normals.push_back(s.norm);
        outMesh.uvs.push_back(uv);
        outMesh.vertexEdgeFlags.push_back(onCageEdge ? 1u : 0u);
        return idx;
    };

    u32 activeCellId = 0u;
    auto emitTri = [&](u32 a, u32 b, u32 c, bool flip, u8 edgeMask) {
        if (flip) {
            outMesh.indices.push_back(a);
            outMesh.indices.push_back(c);
            outMesh.indices.push_back(b);
            // Remap edge bits (bit0=bc, bit1=ca, bit2=ab) under b<->c swap -> bit0 stays bc, bit1<->bit2 swap
            const u8 swapped = static_cast<u8>((edgeMask & 1u) | ((edgeMask & 2u) << 1) | ((edgeMask & 4u) >> 1));
            outMesh.triEdgeFlags.push_back(swapped);
        } else {
            outMesh.indices.push_back(a);
            outMesh.indices.push_back(b);
            outMesh.indices.push_back(c);
            outMesh.triEdgeFlags.push_back(edgeMask);
        }
        outMesh.triCellIds.push_back(activeCellId);
    };

    const size_t evalCount = subsetCellIds.empty() ? cells.size() : subsetCellIds.size();
    for (size_t evalIdx = 0; evalIdx < evalCount; ++evalIdx) {
        const size_t ci = subsetCellIds.empty() ? evalIdx : static_cast<size_t>(subsetCellIds[evalIdx]);
        if (ci >= cells.size()) continue;
        activeCellId = static_cast<u32>(ci);
        const SplineCell& cell = cells[ci];
        if (cell.loops.empty() || cell.loops[0].size() < 2) continue;
        const auto& loop = cell.loops[0];
        const u32 sides = static_cast<u32>(loop.size());
        const bool flip = flips[ci];

        if (cell.loops.size() == 1 && sides >= 2 && sides <= 5) {
            const CellPacket pkt = prepareGregoryPacket(cage, loop, flip);
            const std::vector<Vec2f> cUV = getCellUV(ci, cell, sides);

            if (sides == 4) {
                Vec3f oc0[4], oc1[4], oc2[4], oc3[4];
                if (isOrganic) {
                    loadOrientedEdgeCP(cage, loop[0], oc0);
                    loadOrientedEdgeCP(cage, loop[1], oc1);
                    loadOrientedEdgeCP(cage, loop[2], oc2);
                    loadOrientedEdgeCP(cage, loop[3], oc3);
                }
                const u32 nu = isOrganic ? subdiv : std::max(edgeSub(loop[0].edge), edgeSub(loop[2].edge));
                const u32 nv = isOrganic ? subdiv : std::max(edgeSub(loop[1].edge), edgeSub(loop[3].edge));
                const auto arcB = edgeArcTable(cage, loop[0].edge, loop[0].reversed, nu);
                const auto arcR = edgeArcTable(cage, loop[1].edge, loop[1].reversed, nv);
                const auto arcT = edgeArcTable(cage, loop[2].edge, !loop[2].reversed, nu);
                const auto arcL = edgeArcTable(cage, loop[3].edge, !loop[3].reversed, nv);

                const u32 nx1 = nu + 1;
                std::vector<u32> grid(static_cast<size_t>(nx1) * (nv + 1));
                for (u32 j = 0; j <= nv; ++j) {
                    for (u32 i = 0; i <= nu; ++i) {
                        const f32 u = static_cast<f32>(i) / static_cast<f32>(nu);
                        const f32 v = static_cast<f32>(j) / static_cast<f32>(nv);
                        SurfSample s = isOrganic
                                           ? evalOrgQuadCpu(oc0, oc1, oc2, oc3, u, v, flip ? -1.0f : 1.0f)
                                           : evalQuadGregory(pkt, u, v);
                        if (j == 0)       s.pos = evalCanonicalEdgePos(loop[0], i, nu);
                        else if (j == nv) s.pos = evalCanonicalEdgePos(loop[2], nu - i, nu);
                        else if (i == nu) s.pos = evalCanonicalEdgePos(loop[1], j, nv);
                        else if (i == 0)  s.pos = evalCanonicalEdgePos(loop[3], nv - j, nv);

                        const f64 u0 = arcB[i], u1 = arcT[i], v0 = arcL[j], v1 = arcR[j];
                        const f64 du = u1 - u0, dv = v1 - v0;
                        const f64 denom = (1.0 - du * dv);
                        const f64 ua = (u0 + du * v0) / (std::abs(denom) > 1e-12 ? denom : 1.0);
                        const f64 va = v0 + dv * ua;
                        const Vec2f uv{
                            static_cast<f32>((1.0 - ua) * (1.0 - va) * cUV[0].x + ua * (1.0 - va) * cUV[1].x + ua * va * cUV[2].x + (1.0 - ua) * va * cUV[3].x),
                            static_cast<f32>((1.0 - ua) * (1.0 - va) * cUV[0].y + ua * (1.0 - va) * cUV[1].y + ua * va * cUV[2].y + (1.0 - ua) * va * cUV[3].y)
                        };
                        const bool onEdge = (i == 0 || i == nu || j == 0 || j == nv);
                        grid[j * nx1 + i] = pushVertex(s, uv, onEdge);
                    }
                }
                for (u32 j = 0; j < nv; ++j) {
                    for (u32 i = 0; i < nu; ++i) {
                        const u32 a = grid[j * nx1 + i];
                        const u32 b = grid[j * nx1 + (i + 1)];
                        const u32 c = grid[(j + 1) * nx1 + (i + 1)];
                        const u32 d = grid[(j + 1) * nx1 + i];
                        u8 m1 = 0;
                        if (i + 1 == nu) m1 |= 1u; // bc = right cage edge
                        if (j == 0)      m1 |= 4u; // ab = bottom cage edge
                        u8 m2 = 0;
                        if (j + 1 == nv) m2 |= 1u; // cd = top cage edge
                        if (i == 0)      m2 |= 2u; // da = left cage edge
                        emitTri(a, b, c, flip, m1);
                        emitTri(a, c, d, flip, m2);
                    }
                }
            } else if (sides == 3) {
                Vec3f tc0[4], tc1[4], tc2[4];
                if (isOrganic) {
                    loadOrientedEdgeCP(cage, loop[0], tc0);
                    loadOrientedEdgeCP(cage, loop[1], tc1);
                    loadOrientedEdgeCP(cage, loop[2], tc2);
                }
                const u32 nTri = isOrganic ? subdiv : std::max({edgeSub(loop[0].edge), edgeSub(loop[1].edge), edgeSub(loop[2].edge)});
                const u32 n1 = nTri + 1;
                std::vector<u32> grid(n1 * n1, kInvalidU32);
                for (u32 j = 0; j <= nTri; ++j) {
                    for (u32 i = 0; i <= nTri - j; ++i) {
                        const f32 w1 = static_cast<f32>(i) / static_cast<f32>(nTri);
                        const f32 w2 = static_cast<f32>(j) / static_cast<f32>(nTri);
                        const f32 w0 = std::max(0.0f, 1.0f - w1 - w2);
                        SurfSample s = isOrganic
                                           ? evalOrgTriCpu(tc0, tc1, tc2, w1, w2, flip ? -1.0f : 1.0f)
                                           : evalTriGregory(pkt, w1, w2);
                        if (j == 0)            s.pos = evalCanonicalEdgePos(loop[0], i, nTri);
                        else if (i + j == nTri) s.pos = evalCanonicalEdgePos(loop[1], j, nTri);
                        else if (i == 0)       s.pos = evalCanonicalEdgePos(loop[2], nTri - j, nTri);
                        const Vec2f uv{
                            w0 * cUV[0].x + w1 * cUV[1].x + w2 * cUV[2].x,
                            w0 * cUV[0].y + w1 * cUV[1].y + w2 * cUV[2].y
                        };
                        const bool onEdge = (i == 0 || j == 0 || i + j == nTri);
                        grid[j * n1 + i] = pushVertex(s, uv, onEdge);
                    }
                }
                for (u32 j = 0; j < nTri; ++j) {
                    for (u32 i = 0; i < nTri - j; ++i) {
                        const u32 a = grid[j * n1 + i];
                        const u32 b = grid[j * n1 + (i + 1)];
                        const u32 c = grid[(j + 1) * n1 + i];
                        u8 m1 = 0;
                        if (i + j + 1 == nTri) m1 |= 1u;
                        if (i == 0)            m1 |= 2u;
                        if (j == 0)            m1 |= 4u;
                        emitTri(a, b, c, flip, m1);
                        if (i + j + 1 < nTri) {
                            const u32 d = grid[(j + 1) * n1 + (i + 1)];
                            emitTri(b, d, c, flip, 0u);
                        }
                    }
                }
            } else if (sides == 5) {
                Vec3f oPent[5][4];
                if (isOrganic) {
                    for (int k = 0; k < 5; ++k) loadOrientedEdgeCP(cage, loop[k], oPent[k]);
                }
                const u32 nPent = isOrganic ? subdiv : std::max({edgeSub(loop[0].edge), edgeSub(loop[1].edge), edgeSub(loop[2].edge), edgeSub(loop[3].edge), edgeSub(loop[4].edge)});
                auto evalPentSample = [&](f32 px, f32 py) -> SurfSample {
                    return isOrganic ? evalOrgPentCpu(oPent, px, py, flip ? -1.0f : 1.0f)
                                     : evalPentGregory(pkt, px, py);
                };
                const u32 vC = pushVertex(evalPentSample(0.0f, 0.0f), evalPentMVC(0.0f, 0.0f, cUV), false);
                if (nPent == 1) {
                    u32 cv[5]{};
                    for (int k = 0; k < 5; ++k) {
                        SurfSample samp = evalPentSample(kPentVX[k], kPentVY[k]);
                        samp.pos = evalCanonicalEdgePos(loop[k], 0u, 1u);
                        cv[k] = pushVertex(samp, evalPentMVC(kPentVX[k], kPentVY[k], cUV), true);
                    }
                    for (int k = 0; k < 5; ++k) {
                        emitTri(cv[k], cv[(k + 1) % 5], vC, flip, 4u);
                    }
                } else if (nPent % 2 == 0) {
                    const u32 M = nPent / 2;
                    f32 mX[5]{}, mY[5]{};
                    for (int k = 0; k < 5; ++k) {
                        const int nk = (k + 1) % 5;
                        mX[k] = 0.5f * (kPentVX[k] + kPentVX[nk]);
                        mY[k] = 0.5f * (kPentVY[k] + kPentVY[nk]);
                    }
                    for (int k = 0; k < 5; ++k) {
                        const int prev = (k + 4) % 5;
                        const u32 m1 = M + 1;
                        std::vector<u32> g(m1 * m1);
                        for (u32 t = 0; t <= M; ++t) {
                            for (u32 s = 0; s <= M; ++s) {
                                if (s == M && t == M) {
                                    g[t * m1 + s] = vC;
                                    continue;
                                }
                                const f32 fs = static_cast<f32>(s) / static_cast<f32>(M);
                                const f32 ft = static_cast<f32>(t) / static_cast<f32>(M);
                                const f32 x = (1.0f - fs) * (1.0f - ft) * kPentVX[k] + fs * (1.0f - ft) * mX[k] + (1.0f - fs) * ft * mX[prev];
                                const f32 y = (1.0f - fs) * (1.0f - ft) * kPentVY[k] + fs * (1.0f - ft) * mY[k] + (1.0f - fs) * ft * mY[prev];
                                SurfSample samp = evalPentSample(x, y);
                                if (t == 0)      samp.pos = evalCanonicalEdgePos(loop[k], s, nPent);
                                else if (s == 0) samp.pos = evalCanonicalEdgePos(loop[prev], nPent - t, nPent);
                                g[t * m1 + s] = pushVertex(samp, evalPentMVC(x, y, cUV), t == 0 || s == 0);
                            }
                        }
                        for (u32 t = 0; t < M; ++t) {
                            for (u32 s = 0; s < M; ++s) {
                                const u32 a = g[t * m1 + s];
                                const u32 b = g[t * m1 + (s + 1)];
                                const u32 c = g[(t + 1) * m1 + (s + 1)];
                                const u32 d = g[(t + 1) * m1 + s];
                                emitTri(a, b, c, flip, t == 0 ? 4u : 0u);
                                emitTri(a, c, d, flip, s == 0 ? 2u : 0u);
                            }
                        }
                    }
                } else {
                    // Odd N >= 3: concentric pentagonal rings (matching index.html lines 42599-42630)
                    const u32 R = (nPent + 1) / 2;
                    struct Ring { u32 segs; std::vector<u32> verts; };
                    std::vector<Ring> rings;
                    rings.reserve(R);
                    for (u32 r = 1; r <= R; ++r) {
                        const u32 segs = 2u * r - 1u;
                        const f32 sc   = static_cast<f32>(r) / static_cast<f32>(R);
                        Ring ring{segs, {}};
                        ring.verts.reserve(5u * segs);
                        for (int k = 0; k < 5; ++k) {
                            const int nk = (k + 1) % 5;
                            for (u32 j = 0; j < segs; ++j) {
                                const f32 f = static_cast<f32>(j) / static_cast<f32>(segs);
                                const f32 x = sc * (kPentVX[k] + (kPentVX[nk] - kPentVX[k]) * f);
                                const f32 y = sc * (kPentVY[k] + (kPentVY[nk] - kPentVY[k]) * f);
                                SurfSample samp = evalPentSample(x, y);
                                if (r == R) samp.pos = evalCanonicalEdgePos(loop[k], j, segs);
                                ring.verts.push_back(pushVertex(samp, evalPentMVC(x, y, cUV), r == R));
                            }
                        }
                        rings.push_back(std::move(ring));
                    }
                    for (u32 k = 0; k < 5; ++k) {
                        emitTri(rings[0].verts[k], rings[0].verts[(k + 1) % 5], vC, flip, 0u);
                    }
                    for (size_t r = 0; r + 1 < rings.size(); ++r) {
                        const auto& inner = rings[r];
                        const auto& outer = rings[r + 1];
                        const u32 ki = inner.segs, ko = outer.segs;
                        const bool outerIsCage = (r + 1 == rings.size() - 1);
                        auto inIdx  = [&](u32 k, u32 j) { return (k * ki + j) % (5u * ki); };
                        auto outIdx = [&](u32 k, u32 j) { return (k * ko + j) % (5u * ko); };
                        for (u32 k = 0; k < 5; ++k) {
                            const u8 cageMask = outerIsCage ? 4u : 0u;
                            emitTri(outer.verts[outIdx(k, 0)], outer.verts[outIdx(k, 1)], inner.verts[inIdx(k, 0)], flip, cageMask);
                            for (u32 j = 0; j < ki; ++j) {
                                const u32 a = outer.verts[outIdx(k, j + 1)];
                                const u32 b = outer.verts[outIdx(k, j + 2)];
                                const u32 c = inner.verts[inIdx(k, j + 1)];
                                const u32 d = inner.verts[inIdx(k, j)];
                                emitTri(a, b, c, flip, cageMask);
                                emitTri(a, c, d, flip, 0u);
                            }
                            emitTri(outer.verts[outIdx(k, ko - 1)], outer.verts[outIdx(k, ko)], inner.verts[inIdx(k, ki)], flip, cageMask);
                        }
                    }
                }
            } else if (sides == 2) {
                Vec3f oDig0[4], oDig1[4];
                if (isOrganic) {
                    loadOrientedEdgeCP(cage, loop[0], oDig0);
                    loadOrientedEdgeCP(cage, loop[1], oDig1);
                }
                auto evalDigSample = [&](f32 u, f32 v) -> SurfSample {
                    return isOrganic ? evalOrgDigonCpu(oDig0, oDig1, u, v, flip ? -1.0f : 1.0f)
                                     : evalDigonGregory(pkt, u, v);
                };
                const u32 nDig = isOrganic ? subdiv : std::max(edgeSub(loop[0].edge), edgeSub(loop[1].edge));
                const u32 M = std::max(2u, (nDig + 1u) / 2u);
                auto uvDig = [&](f32 u, f32 v) -> Vec2f {
                    if (cUV.size() >= 4) {
                        return {
                            (1 - u) * (1 - v) * cUV[0].x + u * (1 - v) * cUV[1].x + u * v * cUV[2].x + (1 - u) * v * cUV[3].x,
                            (1 - u) * (1 - v) * cUV[0].y + u * (1 - v) * cUV[1].y + u * v * cUV[2].y + (1 - u) * v * cUV[3].y
                        };
                    }
                    return {
                        cUV[0].x + (cUV[1].x - cUV[0].x) * u,
                        cUV[0].y + (cUV[1].y - cUV[0].y) * u + (v - 0.5f) * 0.25f * std::sin(kPiF * u)
                    };
                };
                SurfSample sStart = evalDigSample(0.0f, 0.5f);
                sStart.pos = evalCanonicalEdgePos(loop[0], 0u, nDig);
                SurfSample sEnd = evalDigSample(1.0f, 0.5f);
                sEnd.pos = evalCanonicalEdgePos(loop[0], nDig, nDig);
                const u32 vStart = pushVertex(sStart, uvDig(0.0f, 0.5f), true);
                const u32 vEnd   = pushVertex(sEnd, uvDig(1.0f, 0.5f), true);
                if (nDig == 1) {
                    const u32 vm = pushVertex(evalDigSample(0.5f, 0.5f), uvDig(0.5f, 0.5f), false);
                    emitTri(vStart, vEnd, vm, flip, 4u);
                } else {
                    std::vector<std::vector<u32>> cols;
                    cols.reserve(nDig - 1);
                    for (u32 i = 1; i < nDig; ++i) {
                        std::vector<u32> col(M + 1);
                        const f32 u = static_cast<f32>(i) / static_cast<f32>(nDig);
                        for (u32 j = 0; j <= M; ++j) {
                            const f32 v = static_cast<f32>(j) / static_cast<f32>(M);
                            SurfSample samp = evalDigSample(u, v);
                            if (j == 0)      samp.pos = evalCanonicalEdgePos(loop[0], i, nDig);
                            else if (j == M) samp.pos = evalCanonicalEdgePos(loop[1], nDig - i, nDig);
                            col[j] = pushVertex(samp, uvDig(u, v), j == 0 || j == M);
                        }
                        cols.push_back(std::move(col));
                    }
                    for (u32 j = 0; j < M; ++j) {
                        emitTri(vStart, cols[0][j], cols[0][j + 1], flip, j == 0 ? 4u : (j + 1 == M ? 2u : 0u));
                    }
                    for (size_t i = 0; i + 1 < cols.size(); ++i) {
                        for (u32 j = 0; j < M; ++j) {
                            emitTri(cols[i][j], cols[i + 1][j], cols[i + 1][j + 1], flip, j == 0 ? 4u : 0u);
                            emitTri(cols[i][j], cols[i + 1][j + 1], cols[i][j + 1], flip, j + 1 == M ? 2u : 0u);
                        }
                    }
                    const auto& lastCol = cols.back();
                    for (u32 j = 0; j < M; ++j) {
                        emitTri(lastCol[j], vEnd, lastCol[j + 1], flip, j == 0 ? 4u : (j + 1 == M ? 1u : 0u));
                    }
                }
            }
        } else {
            // Flat cap (>5 sides): sample boundary cubics at per-edge subdiv, project to Newell plane, ear-clip
            std::vector<Vec3f> ringPos;
            ringPos.reserve(loop.size() * subdiv);
            for (const auto& r : loop) {
                const u32 es = edgeSub(r.edge);
                for (u32 k = 0; k < es; ++k) {
                    ringPos.push_back(evalCanonicalEdgePos(r, k, es));
                }
            }
            if (ringPos.size() < 3) continue;

            // Newell normal
            Vec3f newell{};
            for (size_t i = 0; i < ringPos.size(); ++i) {
                const Vec3f& a = ringPos[i];
                const Vec3f& b = ringPos[(i + 1) % ringPos.size()];
                newell.x += (a.y - b.y) * (a.z + b.z);
                newell.y += (a.z - b.z) * (a.x + b.x);
                newell.z += (a.x - b.x) * (a.y + b.y);
            }
            const Vec3f n = safeNorm(newell);
            const Vec3f upHint = std::abs(n.y) < 0.9f ? Vec3f{0.0f, 1.0f, 0.0f} : Vec3f{1.0f, 0.0f, 0.0f};
            const Vec3f axU = safeNorm(cross(upHint, n));
            const Vec3f axV = cross(n, axU);

            std::vector<Vec2f> poly2D(ringPos.size());
            f32 minU = 1e30f, maxU = -1e30f, minV = 1e30f, maxV = -1e30f;
            for (size_t i = 0; i < ringPos.size(); ++i) {
                const f32 u = dot(ringPos[i], axU);
                const f32 v = dot(ringPos[i], axV);
                poly2D[i] = {u, v};
                minU = std::min(minU, u); maxU = std::max(maxU, u);
                minV = std::min(minV, v); maxV = std::max(maxV, v);
            }

            std::vector<u32> capTris;
            triangulatePlanarPolygon2D(poly2D, capTris);
            const Vec3f outN = flip ? -n : n;
            const u32 baseVert = static_cast<u32>(outMesh.positions.size());
            const f32 invDu = 1.0f / std::max(1e-6f, maxU - minU);
            const f32 invDv = 1.0f / std::max(1e-6f, maxV - minV);
            for (size_t i = 0; i < ringPos.size(); ++i) {
                const Vec2f uv{(poly2D[i].x - minU) * invDu, (poly2D[i].y - minV) * invDv};
                pushVertex({ringPos[i], outN}, uv, true);
            }
            for (size_t t = 0; t + 2 < capTris.size(); t += 3) {
                emitTri(baseVert + capTris[t], baseVert + capTris[t + 1], baseVert + capTris[t + 2], flip, 0u);
            }
        }
    }

    if (outMesh.indices.empty()) {
        if (outError) *outError = "SplinePatch produced zero triangles";
        return false;
    }
    outMesh.recomputeBounds();
    return true;
}

bool evaluateSplinePatch(const SplineCageData& cage,
                         const SplinePatchOptions& options,
                         CanonicalMesh& outMesh,
                         std::string* outError) {
    std::vector<SplineCell> fallback;
    const std::vector<SplineCell>& cells = !cage.sourceCells.empty() ? cage.sourceCells : (fallback = resolveFallbackCells(cage));
    return evaluateSplinePatchInternal(cage, options, cells, {}, outMesh, outError);
}

bool evaluateSplinePatchIncidentCells(const SplineCageData& cage,
                                      const SplinePatchOptions& options,
                                      std::span<const u32> changedVerts,
                                      CanonicalMesh& inOutMesh) {
    if (changedVerts.empty()) return false;
    std::vector<SplineCell> fallback;
    const std::vector<SplineCell>& cells = !cage.sourceCells.empty() ? cage.sourceCells : (fallback = resolveFallbackCells(cage));
    const size_t existingTriCount = inOutMesh.indices.size() / 3u;
    if (cells.empty() || existingTriCount == 0 || inOutMesh.triCellIds.size() != existingTriCount) {
        return evaluateSplinePatchInternal(cage, options, cells, {}, inOutMesh, nullptr);
    }

    // Collect cells incident to any changed control vertex
    std::unordered_set<u32> changedSet(changedVerts.begin(), changedVerts.end());
    std::vector<u32> incidentCellIds;
    std::unordered_set<u32> incidentSet;
    for (u32 ci = 0; ci < static_cast<u32>(cells.size()); ++ci) {
        bool touches = false;
        for (const auto& lp : cells[ci].loops) {
            for (const auto& er : lp) {
                if (er.edge < cage.segments.size()) {
                    const auto& seg = cage.segments[er.edge];
                    if (changedSet.contains(seg.a) || changedSet.contains(seg.b)) {
                        touches = true;
                        break;
                    }
                }
            }
            if (touches) break;
        }
        if (touches) {
            incidentCellIds.push_back(ci);
            incidentSet.insert(ci);
        }
    }
    if (incidentCellIds.empty()) {
        return evaluateSplinePatchInternal(cage, options, cells, {}, inOutMesh, nullptr);
    }

    // In CAD mode, adaptive per-edge subdivision couples opposite edges of 4-sided
    // cells (and all boundary edges of 2/3/5-sided cells). Expand to the full
    // coupled-edge adaptive dependency closure so partial publication matches a
    // fresh full evaluation cell-for-cell with zero T-junctions.
    if (options.mode != SplinePatchMode::Organic && !cage.segments.empty()) {
        std::vector<std::vector<u32>> edgeToCells(cage.segments.size());
        for (u32 ci = 0; ci < static_cast<u32>(cells.size()); ++ci) {
            for (const auto& lp : cells[ci].loops) {
                for (const auto& er : lp) {
                    if (er.edge < edgeToCells.size()) edgeToCells[er.edge].push_back(ci);
                }
            }
        }
        std::vector<u8> visitedEdge(cage.segments.size(), 0u);
        std::vector<u32> edgeQueue;
        auto pushEdge = [&](u32 eid) {
            if (eid < visitedEdge.size() && !visitedEdge[eid]) {
                visitedEdge[eid] = 1u;
                edgeQueue.push_back(eid);
            }
        };
        for (u32 ci : incidentCellIds) {
            for (const auto& lp : cells[ci].loops) {
                for (const auto& er : lp) pushEdge(er.edge);
            }
        }
        for (size_t q = 0; q < edgeQueue.size(); ++q) {
            const u32 eid = edgeQueue[q];
            for (u32 ci : edgeToCells[eid]) {
                if (incidentSet.insert(ci).second) {
                    incidentCellIds.push_back(ci);
                }
                if (cells[ci].loops.size() == 1u) {
                    const auto& lp = cells[ci].loops[0];
                    if (lp.size() == 4u) {
                        for (size_t k = 0; k < 4u; ++k) {
                            if (lp[k].edge == eid) pushEdge(lp[(k + 2u) & 3u].edge);
                        }
                    } else if (lp.size() == 2u || lp.size() == 3u || lp.size() == 5u) {
                        for (const auto& er : lp) pushEdge(er.edge);
                    }
                }
            }
        }
        std::sort(incidentCellIds.begin(), incidentCellIds.end());
    }

    if (incidentCellIds.size() >= cells.size()) {
        return evaluateSplinePatchInternal(cage, options, cells, {}, inOutMesh, nullptr);
    }

    // Evaluate ONLY the dependency-closure cells using the full-cage adaptive
    // edge subdivisions, cell orientations, subdivision clamp and UV table.
    CanonicalMesh partialMesh{};
    if (!evaluateSplinePatchInternal(cage, options, cells, incidentCellIds, partialMesh, nullptr) || partialMesh.indices.empty()) {
        return evaluateSplinePatchInternal(cage, options, cells, {}, inOutMesh, nullptr);
    }

    // Preserve per-cell material slot assignments from existing triangles
    const bool hasTriMats = (inOutMesh.triMaterialIds.size() == existingTriCount);
    std::unordered_map<u32, u16> cellMatSlot;
    if (hasTriMats) {
        for (size_t t = 0; t < existingTriCount; ++t) {
            if (incidentSet.contains(inOutMesh.triCellIds[t]) && inOutMesh.triMaterialIds[t] != 0u) {
                cellMatSlot.try_emplace(inOutMesh.triCellIds[t], inOutMesh.triMaterialIds[t]);
            }
        }
    }

    // Keep unchanged cells verbatim and append updated incident cells
    CanonicalMesh merged{};
    merged.name            = inOutMesh.name;
    merged.hasAuthoredUv   = inOutMesh.hasAuthoredUv;
    merged.creaseAngleDeg  = inOutMesh.creaseAngleDeg;
    merged.materialPalette = inOutMesh.materialPalette;
    merged.hasCustomUvProjection = inOutMesh.hasCustomUvProjection;
    merged.uvProjectionMatrix    = inOutMesh.uvProjectionMatrix;

    const bool hasUvs   = (inOutMesh.uvs.size() == inOutMesh.positions.size());
    const bool hasVef   = (inOutMesh.vertexEdgeFlags.size() == inOutMesh.positions.size());
    const bool hasTef   = (inOutMesh.triEdgeFlags.size() == existingTriCount);

    std::vector<u32> vRemap(inOutMesh.positions.size(), kInvalidU32);
    auto copyOldVert = [&](u32 oldV) -> u32 {
        if (vRemap[oldV] != kInvalidU32) return vRemap[oldV];
        const u32 nv = static_cast<u32>(merged.positions.size());
        vRemap[oldV] = nv;
        merged.positions.push_back(inOutMesh.positions[oldV]);
        merged.normals.push_back(oldV < inOutMesh.normals.size() ? inOutMesh.normals[oldV] : Vec3f{0.0f, 1.0f, 0.0f});
        if (hasUvs) merged.uvs.push_back(inOutMesh.uvs[oldV]);
        if (hasVef) merged.vertexEdgeFlags.push_back(inOutMesh.vertexEdgeFlags[oldV]);
        return nv;
    };

    for (size_t t = 0; t < existingTriCount; ++t) {
        if (incidentSet.contains(inOutMesh.triCellIds[t])) continue;
        merged.indices.push_back(copyOldVert(inOutMesh.indices[t * 3 + 0]));
        merged.indices.push_back(copyOldVert(inOutMesh.indices[t * 3 + 1]));
        merged.indices.push_back(copyOldVert(inOutMesh.indices[t * 3 + 2]));
        merged.triCellIds.push_back(inOutMesh.triCellIds[t]);
        if (hasTef) merged.triEdgeFlags.push_back(inOutMesh.triEdgeFlags[t]);
        if (hasTriMats) merged.triMaterialIds.push_back(inOutMesh.triMaterialIds[t]);
    }

    const u32 baseV = static_cast<u32>(merged.positions.size());
    merged.positions.insert(merged.positions.end(), partialMesh.positions.begin(), partialMesh.positions.end());
    merged.normals.insert(merged.normals.end(), partialMesh.normals.begin(), partialMesh.normals.end());
    if (hasUvs) {
        for (size_t i = 0; i < partialMesh.positions.size(); ++i) {
            merged.uvs.push_back(i < partialMesh.uvs.size() ? partialMesh.uvs[i] : Vec2f{0.0f, 0.0f});
        }
    }
    if (hasVef) {
        for (size_t i = 0; i < partialMesh.positions.size(); ++i) {
            merged.vertexEdgeFlags.push_back(i < partialMesh.vertexEdgeFlags.size() ? partialMesh.vertexEdgeFlags[i] : 0u);
        }
    }
    const size_t partialTriCount = partialMesh.indices.size() / 3u;
    for (size_t t = 0; t < partialTriCount; ++t) {
        merged.indices.push_back(baseV + partialMesh.indices[t * 3 + 0]);
        merged.indices.push_back(baseV + partialMesh.indices[t * 3 + 1]);
        merged.indices.push_back(baseV + partialMesh.indices[t * 3 + 2]);
        const u32 origCi = (t < partialMesh.triCellIds.size()) ? partialMesh.triCellIds[t] : 0u;
        merged.triCellIds.push_back(origCi);
        if (hasTef) merged.triEdgeFlags.push_back(t < partialMesh.triEdgeFlags.size() ? partialMesh.triEdgeFlags[t] : 0u);
        if (hasTriMats) {
            auto it = cellMatSlot.find(origCi);
            merged.triMaterialIds.push_back(it != cellMatSlot.end() ? it->second : 0u);
        }
    }

    merged.recomputeBounds();
    inOutMesh = std::move(merged);
    return true;
}

bool SplinePatchGenerator::generate(const GeneratorInputBlob& input, CanonicalMesh& outMesh) const {
    if (input.payload.empty()) return false;
    SplineAuthoringBlob blob{};
    if (!decodeSplineBlob(input.payload, blob)) return false;
    if (!blob.data.has_value()) return false;

    SplinePatchOptions opts{};
    if (auto m = blob.findStringParam("mode")) {
        opts.mode = (*m == "organic") ? SplinePatchMode::Organic : SplinePatchMode::Cad;
    }
    if (auto sub = blob.findNumberParam("subdivision")) {
        const i32 s = static_cast<i32>(std::lround(*sub));
        opts.subdiv = (s > 0) ? static_cast<u32>(std::clamp(s, 1, static_cast<i32>(kFastPatchMaxSubdiv))) : 6u;
    } else if (auto fsub = blob.findNumberParam("fsubdivision")) {
        const i32 s = static_cast<i32>(std::lround(*fsub));
        if (s > 0) {
            opts.mode   = SplinePatchMode::Organic;
            opts.subdiv = static_cast<u32>(std::clamp(s, 1, static_cast<i32>(kFastPatchMaxSubdiv)));
        } else {
            opts.mode = SplinePatchMode::Cad;
        }
    }
    if (auto lod = blob.findBoolParam("auto lod")) opts.autoLod = *lod;

    return evaluateSplinePatch(*blob.data, opts, outMesh);
}

SplineCageData makeTestCurvedCubeCage(f32 halfExtent, f32 bulge) {
    SplineCageData d{};
    d.version = 4;
    d.approxAngle = 10.0;

    // 8 cube corners
    const f64 h = static_cast<f64>(halfExtent);
    const Vec3d corners[8] = {
        {-h, -h, -h}, {+h, -h, -h}, {+h, +h, -h}, {-h, +h, -h},
        {-h, -h, +h}, {+h, -h, +h}, {+h, +h, +h}, {-h, +h, +h}
    };
    for (int i = 0; i < 8; ++i) {
        d.vertices.push_back({"v" + std::to_string(i), corners[i]});
    }

    // 12 edges with outward tangent handles creating a smooth rounded pillow-cube
    const u32 edges[12][2] = {
        {0, 1}, {1, 2}, {2, 3}, {3, 0}, // back (-Z)
        {4, 5}, {5, 6}, {6, 7}, {7, 4}, // front (+Z)
        {0, 4}, {1, 5}, {2, 6}, {3, 7}  // connecting Z
    };
    const f64 b = static_cast<f64>(bulge) * h;
    for (int i = 0; i < 12; ++i) {
        const u32 a = edges[i][0], c = edges[i][1];
        const Vec3d pa = corners[a], pb = corners[c];
        const Vec3d dir = pb - pa;
        const Vec3d midDir = normalize((pa + pb) * 0.5);
        SplineSegment seg{};
        seg.id = "e" + std::to_string(i);
        seg.a  = a;
        seg.b  = c;
        seg.ha = dir * (1.0 / 3.0) + midDir * b;
        seg.hb = (-dir) * (1.0 / 3.0) + midDir * b;
        seg.sequence = "q" + std::to_string(i);
        seg.hasSoft = true;
        seg.soft = true;
        d.segments.push_back(seg);
        d.sequences.push_back({seg.sequence, false, a, {static_cast<u32>(i)}});
    }

    // 6 quad faces with consistent outward winding
    auto addQuad = [&](std::array<SplineCellEdgeRef, 4> refs) {
        SplineCell cell{};
        cell.loops.push_back({refs[0], refs[1], refs[2], refs[3]});
        d.sourceCells.push_back(std::move(cell));
    };
    addQuad({{{4, false}, {5, false}, {6, false}, {7, false}}});   // +Z
    addQuad({{{3, true},  {2, true},  {1, true},  {0, true}}});    // -Z
    addQuad({{{1, false}, {10, false},{5, true},  {9, true}}});    // +X
    addQuad({{{8, false}, {7, true},  {11, true}, {3, false}}});   // -X
    addQuad({{{2, false}, {11, false},{6, true},  {10, true}}});   // +Y
    addQuad({{{0, false}, {9, false}, {4, true},  {8, true}}});    // -Y
    d.nextId = 32;
    return d;
}

} // namespace frame
