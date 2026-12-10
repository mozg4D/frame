#include "geometry/spline_patch.hpp"
#include "geometry/cad_generators.hpp"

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

        f32 hm = 0.5f * (h0 + h3);
        if (sides == 4u && h0 > 1e-7f * std::max(1.0f, ch) && h3 > 1e-7f * std::max(1.0f, ch)) {
            const u32 opp  = (k + 2u) % 4u;
            const u32 oppN = (opp + 1u) % 4u;
            const Vec3f o0 = pkt.P[3u * opp], o1 = pkt.P[3u * opp + 1u], o2 = pkt.P[3u * opp + 2u], o3 = pkt.P[3u * oppN];
            const Vec3f ch0 = o3 - p0;
            const Vec3f ch1 = o0 - p3;
            const Vec3f chM = bezEval(o0, o1, o2, o3, 0.5f) - bezEval(p0, p1, p2, p3, 0.5f);
            const Vec3f gMid = safeUnit(g0 + g3);
            if (length(gMid) > 0.5f) {
                auto idealSpd = [](Vec3f cVec, Vec3f dir) -> f32 {
                    const f32 Lc = length(cVec);
                    if (Lc < 1e-12f) return 0.0f;
                    const f32 dp = std::clamp(dot(dir, cVec) / Lc, 0.0f, 1.0f);
                    return (2.0f * Lc) / (1.0f + dp);
                };
                const f32 hLin = 0.5f * (h0 + h3);
                const f32 id0 = idealSpd(ch0, safeUnit(b0)) * (1.0f / 3.0f);
                const f32 id1 = idealSpd(ch1, safeUnit(b3)) * (1.0f / 3.0f);
                const f32 idM = idealSpd(chM, gMid) * (1.0f / 3.0f);
                const f32 tau0 = (id0 > 1e-6f) ? std::clamp(length(b0) / std::max(id0, 1e-12f), 0.1f, 2.5f) : 1.0f;
                const f32 tau1 = (id1 > 1e-6f) ? std::clamp(length(b3) / std::max(id1, 1e-12f), 0.1f, 2.5f) : 1.0f;
                const f32 hTarget = 0.5f * (tau0 + tau1) * idM;
                hm = std::clamp(2.0f * hTarget - hLin, 0.25f * hLin, 3.0f * std::max(h0, h3));
            }
        }

        pkt.cd[2u * k + 0u] = (a1 * (2.0f * k0) + a0 * k3 + g0 * (2.0f * hm) + g3 * h0 + res0 * 2.0f + res3) * (1.0f / 3.0f);
        pkt.cd[2u * k + 1u] = (a3 * k0 + a1 * (2.0f * k3) + g0 * h3 + g3 * (2.0f * hm) + res0 + res3 * 2.0f) * (1.0f / 3.0f);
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
        for (const auto& loop : cells[ci].loops) {
            for (const auto& r : loop) {
                inc[r.edge].push_back(EdgeUse{ci, r.reversed});
            }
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
        if (cells[ci].loops.empty() || cells[ci].loops[0].empty()) return 0.0;
        // Common reference point on outer loop so oppositely-wound hole loops subtract exact signed area!
        const auto firstCp = loadNormalizedEdge(cage, cells[ci].loops[0][0].edge, cells[ci].loops[0][0].reversed);
        const Vec3d refPt = Vec3d{firstCp[0].x, firstCp[0].y, firstCp[0].z} - origin;
        Vec3d areaVec2{0.0, 0.0, 0.0};
        for (const auto& loop : cells[ci].loops) {
            std::vector<Vec3d> pts;
            pts.reserve(loop.size() * 2u);
            for (const auto& r : loop) {
                const auto cp = loadNormalizedEdge(cage, r.edge, r.reversed);
                const Vec3f mid = bezEval(cp[0], cp[1], cp[2], cp[3], 0.5f);
                pts.push_back(Vec3d{cp[0].x, cp[0].y, cp[0].z} - origin);
                pts.push_back(Vec3d{mid.x, mid.y, mid.z} - origin);
            }
            const size_t m = pts.size();
            if (m < 3u) continue;
            for (size_t i = 0; i < m; ++i) {
                areaVec2 = areaVec2 + cross(pts[i] - refPt, pts[(i + 1u) % m] - refPt);
            }
        }
        return dot(refPt, areaVec2) / 6.0;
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

// =============================================================================
// Faithful C++23 port of index.html extractCells (L2070-2168):
// 1) 2-core dangling tree pruning
// 2) Planar clustering, half-edge CCW face extraction & even-odd hole nesting
// 3) Chordless spatial 2..5-effective-side cycle DFS (with collinear straight continuation)
// 4) Internal planar partition filtering
// 5) Component-partitioned closed-manifold solver + open-manifold fallback + orientation + boundary filtering
// =============================================================================

namespace cell_extract {

struct ExEdge {
    u32  origSegIdx = 0;
    u32  a = 0;
    u32  b = 0;
    bool boundary = false;
    bool straight = false;
    std::array<Vec3d, 4> cp{};
    Vec3d chord{};
    f64   chordLen = 0.0;
};

struct ExPlane {
    Vec3d n{};
    Vec3d origin{};
    Vec3d uAxis{};
    Vec3d vAxis{};
    f64   d = 0.0;
    u32   order = 0;
    std::vector<u32> seeds;

    Vec2d project(const Vec3d& p) const {
        const Vec3d rel = p - origin;
        return {dot(rel, uAxis), dot(rel, vAxis)};
    }
};

struct ExGraph {
    std::vector<Vec3d>              nodes;
    std::vector<ExEdge>             edges;
    std::vector<std::vector<u32>>   adj; // outgoing half-edges: 2*e (a->b), 2*e+1 (b->a)
    f64                             eps = 1e-7;
    f64                             scale = 1.0;
    u32                             curveSamples = 16;

    u32 from(u32 he) const { return (he & 1u) ? edges[he >> 1u].b : edges[he >> 1u].a; }
    u32 to(u32 he)   const { return (he & 1u) ? edges[he >> 1u].a : edges[he >> 1u].b; }

    bool continues(u32 he1, u32 he2) const {
        const u32 e1 = he1 >> 1u;
        const u32 e2 = he2 >> 1u;
        if (!edges[e1].straight || !edges[e2].straight) return false;
        const Vec3d& a = edges[e1].chord;
        const Vec3d& b = edges[e2].chord;
        const f64 sgn = ((he1 & 1u) == (he2 & 1u)) ? 1.0 : -1.0;
        return (sgn * dot(a, b) > 0.0) &&
               (length(cross(a, b)) < 1e-9 * edges[e1].chordLen * edges[e2].chordLen);
    }

    std::vector<Vec3d> sampleHalfEdge(u32 he) const {
        const auto& e = edges[he >> 1u];
        const auto& cp = e.cp;
        const Vec3d& axis = e.chord;
        const f64 l2 = dot(axis, axis);
        const f64 a0 = dot(cp[1] - cp[0], axis);
        const f64 a1 = dot(cp[2] - cp[0], axis);
        bool straightMono = (a0 >= 0.0 && a1 <= l2 && a0 <= a1);
        if (straightMono) {
            for (int k = 0; k < 4; ++k) {
                if (length(cross(cp[k] - cp[0], axis)) > l2 * 1e-13) { straightMono = false; break; }
            }
        }
        std::vector<Vec3d> out;
        if (straightMono) {
            if (he & 1u) out = {cp[3], cp[0]};
            else         out = {cp[0], cp[3]};
            return out;
        }
        out.reserve(curveSamples + 1u);
        for (u32 i = 0; i <= curveSamples; ++i) {
            const f64 t = static_cast<f64>(i) / static_cast<f64>(curveSamples);
            const f64 s = 1.0 - t;
            out.push_back(cp[0] * (s * s * s) + cp[1] * (3.0 * s * s * t) + cp[2] * (3.0 * s * t * t) + cp[3] * (t * t * t));
        }
        if (he & 1u) std::reverse(out.begin(), out.end());
        return out;
    }

    bool fitPlane(std::span<const Vec3d> pts, ExPlane& out) const {
        if (pts.size() < 3) return false;
        const Vec3d p0 = pts[0];
        Vec3d l{};
        bool hasL = false;
        for (const Vec3d& q : pts) {
            const Vec3d d = q - p0;
            if (length(d) > eps) { l = d; hasL = true; break; }
        }
        if (!hasL) return false;
        const f64 lLen = length(l);
        Vec3d n{};
        bool hasN = false;
        for (const Vec3d& q : pts) {
            const Vec3d c = cross(l, q - p0);
            const f64 cLen = length(c);
            if (cLen > eps * lLen) { n = c * (1.0 / cLen); hasN = true; break; }
        }
        if (!hasN) return false;
        for (const Vec3d& q : pts) {
            if (std::abs(dot(n, q - p0)) > eps) return false;
        }
        // Canonical sign: first component with |n[k]| > 1e-10 must be positive
        if (std::abs(n.x) > 1e-10)      { if (n.x < 0.0) n = -n; }
        else if (std::abs(n.y) > 1e-10) { if (n.y < 0.0) n = -n; }
        else if (std::abs(n.z) > 1e-10) { if (n.z < 0.0) n = -n; }

        const Vec3d ref = (std::abs(n.x) < 0.8) ? Vec3d{1.0, 0.0, 0.0} : Vec3d{0.0, 1.0, 0.0};
        const Vec3d u = normalize(cross(n, ref));
        const Vec3d v = cross(n, u);
        out.n      = n;
        out.origin = p0;
        out.uAxis  = u;
        out.vAxis  = v;
        out.d      = dot(n, p0);
        return true;
    }
};

std::vector<u32> reverseHalfLoop(const std::vector<u32>& loop) {
    std::vector<u32> out(loop.size());
    for (size_t i = 0; i < loop.size(); ++i) out[i] = loop[loop.size() - 1u - i] ^ 1u;
    return out;
}

u32 effectiveLoopSides(const ExGraph& G, const std::vector<u32>& loop) {
    const size_t n = loop.size();
    u32 cnt = 0u;
    for (size_t i = 0; i < n; ++i) {
        if (!G.continues(loop[(i + n - 1u) % n], loop[i])) ++cnt;
    }
    return cnt;
}

bool loopHasChord(const ExGraph& G, const std::vector<u32>& loop) {
    std::unordered_set<u32> verts;
    std::unordered_set<u32> edgeSet;
    std::unordered_set<u64> pairSet;
    verts.reserve(loop.size() * 2u);
    edgeSet.reserve(loop.size() * 2u);
    pairSet.reserve(loop.size() * 2u);
    auto pairKey = [](u32 a, u32 b) -> u64 {
        const u32 lo = std::min(a, b), hi = std::max(a, b);
        return (static_cast<u64>(lo) << 32u) | static_cast<u64>(hi);
    };
    for (u32 he : loop) {
        const u32 u = G.from(he), v = G.to(he);
        verts.insert(u);
        edgeSet.insert(he >> 1u);
        pairSet.insert(pairKey(u, v));
    }
    for (u32 v : verts) {
        for (u32 he : G.adj[v]) {
            const u32 eid = he >> 1u;
            if (edgeSet.contains(eid)) continue;
            const auto& e = G.edges[eid];
            if (verts.contains(e.a) && verts.contains(e.b) && !pairSet.contains(pairKey(e.a, e.b))) {
                return true;
            }
        }
    }
    return false;
}

bool digonNeighborsValid(const ExGraph& G, const std::vector<u32>& loop) {
    if (loop.size() != 2u) return true;
    const u32 va = G.from(loop[0]);
    const u32 vb = G.to(loop[0]);
    std::vector<u32> parallel;
    for (u32 he : G.adj[va]) {
        if (G.to(he) == vb) parallel.push_back(he);
    }
    if (parallel.size() <= 2u) return true;
    const Vec3d h = normalize(G.nodes[vb] - G.nodes[va]);
    const Vec3d f = G.nodes[va];
    const u32 d0 = loop[0] >> 1u;
    const u32 d1 = loop[1] >> 1u;
    constexpr f64 kTs[3] = {0.25, 0.5, 0.75};
    for (f64 t : kTs) {
        struct RadEntry { u32 edge; Vec3d r; };
        std::vector<RadEntry> rads;
        rads.reserve(parallel.size());
        const f64 s = 1.0 - t;
        for (u32 he : parallel) {
            const auto& cp = G.edges[he >> 1u].cp;
            const Vec3d p0 = (he & 1u) ? cp[3] : cp[0];
            const Vec3d p1 = (he & 1u) ? cp[2] : cp[1];
            const Vec3d p2 = (he & 1u) ? cp[1] : cp[2];
            const Vec3d p3 = (he & 1u) ? cp[0] : cp[3];
            const Vec3d pt = p0 * (s * s * s) + p1 * (3.0 * s * s * t) + p2 * (3.0 * s * t * t) + p3 * (t * t * t);
            const Vec3d m = pt - f;
            const Vec3d g = m - h * dot(m, h);
            const f64 gl = length(g);
            if (gl > G.eps) rads.push_back({he >> 1u, g * (1.0 / gl)});
        }
        const RadEntry* c0 = nullptr;
        const RadEntry* c1 = nullptr;
        for (const auto& re : rads) {
            if (re.edge == d0) c0 = &re;
            if (re.edge == d1) c1 = &re;
        }
        if (!c0 || !c1) continue;
        auto angleOf = [&](const Vec3d& r) -> f64 {
            f64 a = std::atan2(dot(h, cross(c0->r, r)), dot(c0->r, r));
            if (a < 0.0) a += 2.0 * kPiD;
            return a;
        };
        const f64 gAng = angleOf(c1->r);
        constexpr f64 kB = 1e-7;
        bool ok1 = (gAng <= kPiD + kB);
        bool ok2 = (2.0 * kPiD - gAng <= kPiD + kB);
        for (const auto& re : rads) {
            if (re.edge == d0 || re.edge == d1) continue;
            const f64 a = angleOf(re.r);
            if (a > kB && a < gAng - kB) ok1 = false;
            if (a > gAng + kB && a < 2.0 * kPiD - kB) ok2 = false;
        }
        if (!ok1 && !ok2) return false;
    }
    return true;
}

struct ExCandidate {
    std::vector<std::vector<u32>> loops; // half-edges
    std::vector<u32>              edgeIds; // distinct undirected edges across all loops
    bool                          planar = false;
    f64                           area   = 0.0;
    u32                           sides  = 0;
    f64                           cost   = 0.0;
};

struct ShellCheckResult {
    bool              valid = false;
    std::vector<i8>   flip;
    u32               components = 0;
    u32               pinchedCount = 0;
};

ShellCheckResult checkClosedShell(const ExGraph& G, const std::vector<ExCandidate>& cands, const std::vector<u32>& chosen) {
    ShellCheckResult res{};
    const size_t m = G.edges.size();
    const size_t nv = G.nodes.size();
    struct Inc { u32 si; u8 sign; };
    std::vector<std::vector<Inc>> eInc(m);
    std::vector<std::unordered_map<u32, std::vector<u32>>> vLink(nv);

    for (u32 si = 0; si < static_cast<u32>(chosen.size()); ++si) {
        const auto& cand = cands[chosen[si]];
        for (const auto& lp : cand.loops) {
            const size_t L = lp.size();
            for (size_t k = 0; k < L; ++k) {
                const u32 he = lp[k];
                const u32 prev = lp[(k + L - 1u) % L];
                const u32 eid = he >> 1u;
                const u32 peid = prev >> 1u;
                const u32 v = G.from(he);
                eInc[eid].push_back({si, static_cast<u8>(he & 1u)});
                vLink[v][peid].push_back(eid);
                vLink[v][eid].push_back(peid);
            }
        }
    }
    for (const auto& list : eInc) {
        if (list.size() != 2u) return res;
    }
    for (size_t v = 0; v < nv; ++v) {
        const auto& mp = vLink[v];
        if (mp.empty()) return res;
        for (const auto& [ek, nbs] : mp) {
            if (nbs.size() != 2u) return res;
        }
        std::unordered_set<u32> seen;
        u32 fans = 0;
        for (const auto& [ek, _] : mp) {
            if (seen.contains(ek)) continue;
            ++fans;
            std::vector<u32> st{ek};
            while (!st.empty()) {
                const u32 cur = st.back(); st.pop_back();
                if (!seen.insert(cur).second) continue;
                for (u32 nb : mp.at(cur)) {
                    if (!seen.contains(nb)) st.push_back(nb);
                }
            }
        }
        if (fans > 1u) ++res.pinchedCount;
    }

    std::vector<std::vector<std::pair<u32, i8>>> adj(chosen.size());
    for (const auto& list : eInc) {
        const i8 diff = (list[0].sign == list[1].sign) ? 1 : 0;
        adj[list[0].si].push_back({list[1].si, diff});
        adj[list[1].si].push_back({list[0].si, diff});
    }
    res.flip.assign(chosen.size(), -1);
    for (size_t i = 0; i < chosen.size(); ++i) {
        if (res.flip[i] >= 0) continue;
        ++res.components;
        res.flip[i] = 0;
        std::vector<u32> st{static_cast<u32>(i)};
        while (!st.empty()) {
            const u32 u = st.back(); st.pop_back();
            for (const auto& [v, diff] : adj[u]) {
                const i8 want = res.flip[u] ^ diff;
                if (res.flip[v] < 0) { res.flip[v] = want; st.push_back(v); }
                else if (res.flip[v] != want) return ShellCheckResult{};
            }
        }
    }
    res.valid = true;
    return res;
}

ShellCheckResult checkOpenShell(const ExGraph& G, const std::vector<ExCandidate>& cands, const std::vector<u32>& chosen) {
    ShellCheckResult res{};
    const size_t m = G.edges.size();
    struct Inc { u32 si; u8 sign; };
    std::vector<std::vector<Inc>> eInc(m);
    for (u32 si = 0; si < static_cast<u32>(chosen.size()); ++si) {
        for (const auto& lp : cands[chosen[si]].loops) {
            for (u32 he : lp) {
                auto& list = eInc[he >> 1u];
                list.push_back({si, static_cast<u8>(he & 1u)});
                if (list.size() > 2u) return res;
            }
        }
    }
    std::vector<std::vector<std::pair<u32, i8>>> adj(chosen.size());
    for (const auto& list : eInc) {
        if (list.size() == 2u) {
            const i8 diff = (list[0].sign == list[1].sign) ? 1 : 0;
            adj[list[0].si].push_back({list[1].si, diff});
            adj[list[1].si].push_back({list[0].si, diff});
        }
    }
    res.flip.assign(chosen.size(), -1);
    for (size_t i = 0; i < chosen.size(); ++i) {
        if (res.flip[i] >= 0) continue;
        ++res.components;
        res.flip[i] = 0;
        std::vector<u32> st{static_cast<u32>(i)};
        while (!st.empty()) {
            const u32 u = st.back(); st.pop_back();
            for (const auto& [v, diff] : adj[u]) {
                const i8 want = res.flip[u] ^ diff;
                if (res.flip[v] < 0) { res.flip[v] = want; st.push_back(v); }
                else if (res.flip[v] != want) return ShellCheckResult{};
            }
        }
    }
    res.valid = true;
    return res;
}

struct SubProblem {
    ExGraph                  G;
    std::vector<ExCandidate> S;
    std::vector<u32>         candMap;
};

std::vector<SubProblem> partitionComponents(const ExGraph& G, const std::vector<ExCandidate>& S) {
    const size_t m = G.edges.size();
    std::vector<u32> parent(m);
    std::iota(parent.begin(), parent.end(), 0u);
    auto findRoot = [&](u32 x) {
        while (parent[x] != x) { parent[x] = parent[parent[x]]; x = parent[x]; }
        return x;
    };
    for (const auto& c : S) {
        if (c.edgeIds.empty()) continue;
        const u32 r0 = findRoot(c.edgeIds[0]);
        for (u32 eid : c.edgeIds) parent[findRoot(eid)] = r0;
    }
    std::unordered_map<u32, std::vector<u32>> groups;
    for (u32 i = 0; i < static_cast<u32>(m); ++i) groups[findRoot(i)].push_back(i);
    if (groups.size() < 2u) return {};

    // Deterministic order by smallest edge index in each group
    std::vector<std::vector<u32>> orderedGroups;
    orderedGroups.reserve(groups.size());
    for (auto& [_, elist] : groups) orderedGroups.push_back(std::move(elist));
    std::sort(orderedGroups.begin(), orderedGroups.end(), [](const auto& a, const auto& b) { return a[0] < b[0]; });

    std::vector<SubProblem> out;
    out.reserve(orderedGroups.size());
    for (const auto& elist : orderedGroups) {
        SubProblem sub{};
        sub.G.eps = G.eps;
        sub.G.scale = G.scale;
        sub.G.curveSamples = G.curveSamples;
        std::unordered_map<u32, u32> emap;
        std::unordered_map<u32, u32> vmap;
        emap.reserve(elist.size() * 2u);
        for (u32 idx = 0; idx < static_cast<u32>(elist.size()); ++idx) emap[elist[idx]] = idx;
        for (u32 origE : elist) {
            const auto& e = G.edges[origE];
            if (!vmap.contains(e.a)) { vmap[e.a] = static_cast<u32>(sub.G.nodes.size()); sub.G.nodes.push_back(G.nodes[e.a]); }
            if (!vmap.contains(e.b)) { vmap[e.b] = static_cast<u32>(sub.G.nodes.size()); sub.G.nodes.push_back(G.nodes[e.b]); }
        }
        sub.G.adj.resize(sub.G.nodes.size());
        sub.G.edges.reserve(elist.size());
        for (u32 idx = 0; idx < static_cast<u32>(elist.size()); ++idx) {
            ExEdge ne = G.edges[elist[idx]];
            ne.a = vmap[ne.a];
            ne.b = vmap[ne.b];
            sub.G.adj[ne.a].push_back(2u * idx);
            sub.G.adj[ne.b].push_back(2u * idx + 1u);
            sub.G.edges.push_back(ne);
        }
        for (u32 ci = 0; ci < static_cast<u32>(S.size()); ++ci) {
            if (!S[ci].edgeIds.empty() && emap.contains(S[ci].edgeIds[0])) {
                ExCandidate nc = S[ci];
                for (u32& eid : nc.edgeIds) eid = emap[eid];
                for (auto& lp : nc.loops) {
                    for (u32& he : lp) he = 2u * emap[he >> 1u] + (he & 1u);
                }
                sub.S.push_back(std::move(nc));
                sub.candMap.push_back(ci);
            }
        }
        out.push_back(std::move(sub));
    }
    return out;
}

bool findOrientConflict(size_t nodeCount, const std::vector<std::vector<std::pair<u32, i8>>>& adj, u32 activeLimit, std::vector<u32>& outCycle) {
    outCycle.clear();
    std::vector<i8> flip(nodeCount, -1);
    std::vector<i32> parent(nodeCount, -1);
    std::vector<u32> depth(nodeCount, 0);
    std::vector<u32> q;
    for (u32 start = 0; start < static_cast<u32>(nodeCount); ++start) {
        if (flip[start] >= 0 || adj[start].empty()) continue;
        flip[start] = 0;
        q.clear();
        q.push_back(start);
        for (size_t head = 0; head < q.size(); ++head) {
            const u32 u = q[head];
            for (const auto& [v, diff] : adj[u]) {
                const i8 want = flip[u] ^ diff;
                if (flip[v] < 0) {
                    flip[v] = want;
                    parent[v] = static_cast<i32>(u);
                    depth[v] = depth[u] + 1u;
                    q.push_back(v);
                } else if (flip[v] != want) {
                    std::unordered_set<u32> cyc;
                    i32 a = static_cast<i32>(u), b = static_cast<i32>(v);
                    while (a >= 0 && b >= 0 && depth[a] > depth[b]) {
                        if (static_cast<u32>(a) < activeLimit) cyc.insert(static_cast<u32>(a));
                        a = parent[a];
                    }
                    while (a >= 0 && b >= 0 && depth[b] > depth[a]) {
                        if (static_cast<u32>(b) < activeLimit) cyc.insert(static_cast<u32>(b));
                        b = parent[b];
                    }
                    while (a >= 0 && b >= 0 && a != b) {
                        if (static_cast<u32>(a) < activeLimit) cyc.insert(static_cast<u32>(a));
                        if (static_cast<u32>(b) < activeLimit) cyc.insert(static_cast<u32>(b));
                        a = parent[a];
                        b = parent[b];
                    }
                    if (a >= 0 && static_cast<u32>(a) < activeLimit) cyc.insert(static_cast<u32>(a));
                    outCycle.assign(cyc.begin(), cyc.end());
                    std::sort(outCycle.begin(), outCycle.end());
                    return true;
                }
            }
        }
    }
    return false;
}

std::vector<u32> solveOpenComponent(const ExGraph& G, const std::vector<ExCandidate>& S, u32 budget) {
    if (S.empty()) return {};
    const size_t m = G.edges.size();
    const size_t k = S.size();
    std::vector<std::vector<u32>> inc(m);
    std::vector<std::unordered_map<u32, u8>> candEdgeSigns(k);
    for (u32 i = 0; i < static_cast<u32>(k); ++i) {
        for (const auto& lp : S[i].loops) {
            for (u32 he : lp) {
                const u32 eid = he >> 1u;
                candEdgeSigns[i][eid] = static_cast<u8>(he & 1u);
                inc[eid].push_back(i);
            }
        }
    }

    // Active candidates are those sharing any edge with >2 candidates
    std::vector<u8> alive(k, 1u);
    std::vector<u16> deg(m, 0u);
    for (size_t eid = 0; eid < m; ++eid) deg[eid] = static_cast<u16>(inc[eid].size());

    // Exact bounded drop search over small over-constrained set, falling back to greedy cost-guided drops
    std::vector<u32> active;
    for (u32 i = 0; i < static_cast<u32>(k); ++i) {
        for (u32 eid : S[i].edgeIds) {
            if (inc[eid].size() > 2u) { active.push_back(i); break; }
        }
    }
    if (!active.empty()) {
        auto overHits = [&](u32 ci) -> u32 {
            u32 cnt = 0;
            for (u32 eid : S[ci].edgeIds) if (deg[eid] > 2u) ++cnt;
            return cnt;
        };
        auto newUnused = [&](u32 ci) -> u32 {
            u32 cnt = 0;
            for (u32 eid : S[ci].edgeIds) if (deg[eid] == 1u) ++cnt;
            return cnt;
        };
        // Fast bounded search when active set is modest
        if (active.size() <= 48u) {
            u32 bestU = UINT32_MAX, bestDrop = UINT32_MAX;
            f64 bestCost = std::numeric_limits<f64>::infinity();
            std::vector<u8> bestAlive;
            u32 curUnused = 0u, curDrop = 0u, nodes = 0u;
            f64 curCost = 0.0;
            for (u32 ci : active) curCost += S[ci].cost;
            std::vector<u8> locked(k, 0u);
            std::vector<u16> lockedDeg(m, 0u);
            for (size_t eid = 0; eid < m; ++eid) {
                for (u32 ci : inc[eid]) {
                    if (std::find(active.begin(), active.end(), ci) == active.end()) ++lockedDeg[eid];
                }
            }
            bool limited = false;
            auto search = [&](auto& self) -> void {
                if (++nodes > budget) { limited = true; return; }
                if (curUnused > bestU) return;
                i32 pickEdge = -1;
                u32 pickSlack = UINT32_MAX, pickDeg = 0;
                for (size_t eid = 0; eid < m; ++eid) {
                    if (deg[eid] <= 2u) continue;
                    const u32 need = deg[eid] - 2u;
                    if (lockedDeg[eid] > 2u) return;
                    const u32 avail = deg[eid] - lockedDeg[eid];
                    if (avail < need) return;
                    const u32 slack = avail - need;
                    if (slack < pickSlack || (slack == pickSlack && deg[eid] > pickDeg)) {
                        pickSlack = slack; pickDeg = deg[eid]; pickEdge = static_cast<i32>(eid);
                    }
                }
                if (pickEdge < 0) {
                    if (curUnused < bestU ||
                        (curUnused == bestU && curDrop < bestDrop) ||
                        (curUnused == bestU && curDrop == bestDrop && curCost < bestCost)) {
                        bestU = curUnused; bestDrop = curDrop; bestCost = curCost;
                        bestAlive = alive;
                    }
                    return;
                }
                const u32 needDrop = deg[pickEdge] - 2u;
                std::vector<u32> opts;
                for (u32 ci : inc[pickEdge]) if (alive[ci] && !locked[ci]) opts.push_back(ci);
                if (opts.size() < needDrop) return;
                std::sort(opts.begin(), opts.end(), [&](u32 a, u32 b) {
                    const u32 na = newUnused(a), nb = newUnused(b);
                    if (na != nb) return na < nb;
                    const u32 oa = overHits(a), ob = overHits(b);
                    if (oa != ob) return oa > ob;
                    if (S[a].cost != S[b].cost) return S[a].cost > S[b].cost;
                    return a < b;
                });
                std::vector<u32> lockedHere;
                for (size_t idx = 0; idx + needDrop <= opts.size(); ++idx) {
                    const u32 ci = opts[idx];
                    alive[ci] = 0u; ++curDrop; curCost -= S[ci].cost;
                    for (u32 eid : S[ci].edgeIds) if (--deg[eid] == 0u) ++curUnused;
                    self(self);
                    alive[ci] = 1u; --curDrop; curCost += S[ci].cost;
                    for (u32 eid : S[ci].edgeIds) if (deg[eid]++ == 0u) --curUnused;
                    if (limited) break;
                    if (idx + needDrop < opts.size()) {
                        bool okLock = true;
                        for (u32 eid : S[ci].edgeIds) if (++lockedDeg[eid] > 2u) okLock = false;
                        if (!okLock) {
                            for (u32 eid : S[ci].edgeIds) --lockedDeg[eid];
                            break;
                        }
                        locked[ci] = 1u;
                        lockedHere.push_back(ci);
                    }
                }
                for (u32 ci : lockedHere) {
                    locked[ci] = 0u;
                    for (u32 eid : S[ci].edgeIds) --lockedDeg[eid];
                }
            };
            search(search);
            if (!bestAlive.empty()) alive = std::move(bestAlive);
        }
        // Recompute deg and finish any remaining >2 edges greedily
        std::fill(deg.begin(), deg.end(), u16{0});
        for (u32 i = 0; i < static_cast<u32>(k); ++i) {
            if (alive[i]) for (u32 eid : S[i].edgeIds) ++deg[eid];
        }
        for (;;) {
            i32 bestCi = -1;
            u32 bestNu = UINT32_MAX, bestOh = 0;
            f64 bestC = -1.0;
            for (u32 ci = 0; ci < static_cast<u32>(k); ++ci) {
                if (!alive[ci]) continue;
                const u32 oh = overHits(ci);
                if (oh == 0u) continue;
                const u32 nu = newUnused(ci);
                const f64 c = S[ci].cost;
                if (bestCi < 0 || nu < bestNu || (nu == bestNu && (oh > bestOh || (oh == bestOh && c > bestC)))) {
                    bestCi = static_cast<i32>(ci); bestNu = nu; bestOh = oh; bestC = c;
                }
            }
            if (bestCi < 0) break;
            alive[bestCi] = 0u;
            for (u32 eid : S[bestCi].edgeIds) --deg[eid];
        }
    }

    std::vector<u32> kept;
    for (u32 i = 0; i < static_cast<u32>(k); ++i) if (alive[i]) kept.push_back(i);

    // Resolve any remaining orientation conflicts (odd cycles)
    while (!checkOpenShell(G, S, kept).valid && !kept.empty()) {
        std::vector<std::vector<std::pair<u32, u8>>> eInc(m);
        for (u32 idx = 0; idx < static_cast<u32>(kept.size()); ++idx) {
            for (const auto& [eid, sgn] : candEdgeSigns[kept[idx]]) eInc[eid].push_back({idx, sgn});
        }
        std::vector<std::vector<std::pair<u32, i8>>> gadj(kept.size());
        for (const auto& list : eInc) {
            if (list.size() == 2u) {
                const i8 diff = (list[0].second == list[1].second) ? 1 : 0;
                gadj[list[0].first].push_back({list[1].first, diff});
                gadj[list[1].first].push_back({list[0].first, diff});
            }
        }
        std::vector<u32> odd;
        if (!findOrientConflict(kept.size(), gadj, static_cast<u32>(kept.size()), odd) || odd.empty()) break;
        std::sort(odd.begin(), odd.end(), [&](u32 a, u32 b) {
            u32 da = 0, db = 0;
            for (u32 eid : S[kept[a]].edgeIds) if (eInc[eid].size() == 1u) ++da;
            for (u32 eid : S[kept[b]].edgeIds) if (eInc[eid].size() == 1u) ++db;
            if (da != db) return da < db;
            if (S[kept[a]].cost != S[kept[b]].cost) return S[kept[a]].cost > S[kept[b]].cost;
            return kept[a] < kept[b];
        });
        kept.erase(kept.begin() + static_cast<ptrdiff_t>(odd[0]));
    }
    return kept;
}

bool solveClosedShell(const ExGraph& G,
                      const std::vector<ExCandidate>& S,
                      u32 maxSearchNodes,
                      bool partitioned,
                      std::vector<u32>& outChosen,
                      bool& outLimited) {
    outChosen.clear();
    outLimited = false;
    if (S.empty() || G.edges.empty()) return false;

    if (!partitioned) {
        auto parts = partitionComponents(G, S);
        if (!parts.empty()) {
            const u32 subBudget = std::max(100u, maxSearchNodes / static_cast<u32>(parts.size()));
            bool allOk = true;
            for (const auto& part : parts) {
                std::vector<u32> subChosen;
                bool subLim = false;
                if (solveClosedShell(part.G, part.S, subBudget, true, subChosen, subLim)) {
                    for (u32 idx : subChosen) outChosen.push_back(part.candMap[idx]);
                } else {
                    allOk = false;
                }
                outLimited |= subLim;
            }
            if (!allOk) { outChosen.clear(); return false; }
            return true;
        }
    }

    const size_t m = G.edges.size();
    const size_t k = S.size();
    std::vector<std::vector<u32>> eCands(m);
    for (u32 ci = 0; ci < static_cast<u32>(k); ++ci) {
        for (u32 eid : S[ci].edgeIds) eCands[eid].push_back(ci);
    }

    // Forced fast path: every edge has exact candidate degree 2
    bool allDeg2 = true;
    for (const auto& list : eCands) { if (list.size() != 2u) { allDeg2 = false; break; } }
    if (allDeg2) {
        std::vector<u32> all(k);
        std::iota(all.begin(), all.end(), 0u);
        if (checkClosedShell(G, S, all).valid) {
            outChosen = std::move(all);
            return true;
        }
    }
    for (const auto& list : eCands) { if (list.size() < 2u) return false; }

    std::vector<u8> edgeUse(m, 0u);
    std::vector<u8> active(k, 0u);
    std::vector<u8> banned(k, 0u);
    std::vector<u32> cur;
    std::vector<u32> best;
    f64 bestCost = std::numeric_limits<f64>::infinity();
    u32 nodes = 0u;

    auto canAdd = [&](u32 ci) -> bool {
        if (active[ci] || banned[ci]) return false;
        for (u32 eid : S[ci].edgeIds) if (edgeUse[eid] >= 2u) return false;
        return true;
    };

    auto dfs = [&](auto& self, f64 curCost) -> void {
        if (++nodes > maxSearchNodes) { outLimited = true; return; }
        if (curCost >= bestCost) return;

        i32 pickEdge = -1;
        u32 pickNeed = 0u;
        std::vector<u32> bestOpts;
        for (size_t eid = 0; eid < m; ++eid) {
            if (edgeUse[eid] >= 2u) continue;
            const u32 need = 2u - edgeUse[eid];
            std::vector<u32> opts;
            for (u32 ci : eCands[eid]) if (canAdd(ci)) opts.push_back(ci);
            if (opts.size() < need) return;
            if (pickEdge < 0 || opts.size() < bestOpts.size()) {
                pickEdge = static_cast<i32>(eid);
                pickNeed = need;
                bestOpts = std::move(opts);
                if (bestOpts.size() == need) break;
            }
        }
        if (pickEdge < 0) {
            if (checkClosedShell(G, S, cur).valid) {
                best = cur;
                bestCost = curCost;
            }
            return;
        }

        std::sort(bestOpts.begin(), bestOpts.end(), [&](u32 a, u32 b) {
            if (S[a].cost != S[b].cost) return S[a].cost < S[b].cost;
            return a < b;
        });

        std::vector<u32> bannedHere;
        for (size_t idx = 0; idx + pickNeed <= bestOpts.size(); ++idx) {
            const u32 ci = bestOpts[idx];
            active[ci] = 1u;
            cur.push_back(ci);
            for (u32 eid : S[ci].edgeIds) ++edgeUse[eid];
            self(self, curCost + S[ci].cost);
            for (u32 eid : S[ci].edgeIds) --edgeUse[eid];
            cur.pop_back();
            active[ci] = 0u;
            banned[ci] = 1u;
            bannedHere.push_back(ci);
            if (outLimited) break;
        }
        for (u32 ci : bannedHere) banned[ci] = 0u;
    };

    dfs(dfs, 0.0);
    if (outLimited || best.empty()) return false;
    outChosen = std::move(best);
    return true;
}

std::vector<u32> solveOpenFallback(const ExGraph& G, const std::vector<ExCandidate>& S, u32 budget) {
    auto parts = partitionComponents(G, S);
    if (parts.empty()) return solveOpenComponent(G, S, budget);
    const u32 subBudget = std::max(1000u, budget / static_cast<u32>(parts.size()));
    std::vector<u32> out;
    for (const auto& part : parts) {
        if (part.S.empty()) continue;
        std::vector<u32> sub;
        bool lim = false;
        if (solveClosedShell(part.G, part.S, subBudget, true, sub, lim) && !lim) {
            for (u32 idx : sub) out.push_back(part.candMap[idx]);
        } else {
            auto openSub = solveOpenComponent(part.G, part.S, subBudget);
            for (u32 idx : openSub) out.push_back(part.candMap[idx]);
        }
    }
    return out;
}

bool pointInPoly2DLocal(const Vec2d& pt, const std::vector<Vec2d>& poly) {
    bool inside = false;
    const size_t n = poly.size();
    for (size_t i = 0, j = n - 1u; i < n; j = i++) {
        const Vec2d& a = poly[i];
        const Vec2d& b = poly[j];
        if (((a.y > pt.y) != (b.y > pt.y)) &&
            (pt.x < (b.x - a.x) * (pt.y - a.y) / (b.y - a.y) + a.x)) {
            inside = !inside;
        }
    }
    return inside;
}

bool polyStrictlyContains(const std::vector<Vec2d>& outer, const std::vector<Vec2d>& inner, f64 eps) {
    const size_t no = outer.size();
    for (const Vec2d& pt : inner) {
        if (!pointInPoly2DLocal(pt, outer)) return false;
        for (size_t i = 0; i < no; ++i) {
            const Vec2d& r = outer[i];
            const Vec2d& s = outer[(i + 1u) % no];
            const f64 ox = s.x - r.x, oy = s.y - r.y;
            const f64 l2 = ox * ox + oy * oy;
            const f64 t = (l2 > 0.0) ? std::clamp(((pt.x - r.x) * ox + (pt.y - r.y) * oy) / l2, 0.0, 1.0) : 0.0;
            const f64 dx = pt.x - r.x - t * ox;
            const f64 dy = pt.y - r.y - t * oy;
            if (std::hypot(dx, dy) <= eps) return false;
        }
    }
    return true;
}

f64 polySignedArea2D(const std::vector<Vec2d>& poly) {
    f64 a = 0.0;
    const size_t n = poly.size();
    for (size_t i = 0; i < n; ++i) {
        const Vec2d& p = poly[i];
        const Vec2d& q = poly[(i + 1u) % n];
        a += p.x * q.y - p.y * q.x;
    }
    return 0.5 * a;
}

std::vector<SplineCell> extractCellsFromCage(const SplineCageData& cage) {
    std::vector<SplineCell> result;
    if (cage.vertices.empty() || cage.segments.empty()) return result;

    // 1. Build initial graph & compute scale-relative tolerance matching index.html (1e-7 * bboxMaxExtent)
    Vec3d bmin{1e30, 1e30, 1e30}, bmax{-1e30, -1e30, -1e30};
    for (const auto& v : cage.vertices) {
        bmin.x = std::min(bmin.x, v.pos.x); bmin.y = std::min(bmin.y, v.pos.y); bmin.z = std::min(bmin.z, v.pos.z);
        bmax.x = std::max(bmax.x, v.pos.x); bmax.y = std::max(bmax.y, v.pos.y); bmax.z = std::max(bmax.z, v.pos.z);
    }
    const f64 extent = std::max({bmax.x - bmin.x, bmax.y - bmin.y, bmax.z - bmin.z});
    const f64 scale  = (extent > 1e-9) ? extent : 1.0;
    const f64 eps    = 1e-7 * scale;

    auto buildSubgraph = [&](const std::vector<u32>& activeSegs) -> ExGraph {
        ExGraph G{};
        G.scale = scale;
        G.eps   = eps;
        G.curveSamples = 16u;
        std::vector<i32> vRemap(cage.vertices.size(), -1);
        for (u32 si : activeSegs) {
            const auto& seg = cage.segments[si];
            if (seg.a >= cage.vertices.size() || seg.b >= cage.vertices.size() || seg.a == seg.b) continue;
            const Vec3d pa = cage.vertices[seg.a].pos;
            const Vec3d pb = cage.vertices[seg.b].pos;
            const Vec3d chord = pb - pa;
            const f64 chLen = length(chord);
            if (chLen < eps) continue;
            if (vRemap[seg.a] < 0) { vRemap[seg.a] = static_cast<i32>(G.nodes.size()); G.nodes.push_back(pa); }
            if (vRemap[seg.b] < 0) { vRemap[seg.b] = static_cast<i32>(G.nodes.size()); G.nodes.push_back(pb); }
            const bool zeroH = (length(seg.ha) <= 1e-12 && length(seg.hb) <= 1e-12);
            ExEdge e{};
            e.origSegIdx = si;
            e.a          = static_cast<u32>(vRemap[seg.a]);
            e.b          = static_cast<u32>(vRemap[seg.b]);
            e.boundary   = seg.boundary;
            e.chord      = chord;
            e.chordLen   = chLen;
            e.cp[0]      = pa;
            e.cp[1]      = zeroH ? (pa + chord * (1.0 / 3.0)) : (pa + seg.ha);
            e.cp[2]      = zeroH ? (pa + chord * (2.0 / 3.0)) : (pb + seg.hb);
            e.cp[3]      = pb;
            e.straight   = true;
            for (int k = 0; k < 4; ++k) {
                if (length(cross(e.cp[k] - e.cp[0], chord)) > eps * chLen) { e.straight = false; break; }
            }
            G.edges.push_back(e);
        }
        G.adj.resize(G.nodes.size());
        for (u32 ei = 0; ei < static_cast<u32>(G.edges.size()); ++ei) {
            G.adj[G.edges[ei].a].push_back(2u * ei);
            G.adj[G.edges[ei].b].push_back(2u * ei + 1u);
        }
        return G;
    };

    std::vector<u32> allSegs(cage.segments.size());
    std::iota(allSegs.begin(), allSegs.end(), 0u);
    ExGraph G = buildSubgraph(allSegs);
    if (G.edges.empty()) return result;

    // 2-core pruning: iteratively peel degree < 2 vertices & dangling edges
    {
        std::vector<u32> deg(G.nodes.size());
        std::vector<u32> stack;
        for (u32 v = 0; v < static_cast<u32>(G.nodes.size()); ++v) {
            deg[v] = static_cast<u32>(G.adj[v].size());
            if (deg[v] < 2u) stack.push_back(v);
        }
        std::vector<u8> peeledEdge(G.edges.size(), 0u);
        bool anyPeeled = false;
        while (!stack.empty()) {
            const u32 v = stack.back(); stack.pop_back();
            for (u32 he : G.adj[v]) {
                const u32 eid = he >> 1u;
                if (peeledEdge[eid]) continue;
                peeledEdge[eid] = 1u;
                anyPeeled = true;
                const u32 w = G.to(he);
                if (deg[v] > 0) --deg[v];
                if (deg[w] > 0 && --deg[w] == 1u) stack.push_back(w);
            }
        }
        if (anyPeeled) {
            std::vector<u32> keptSegs;
            for (size_t ei = 0; ei < G.edges.size(); ++ei) {
                if (!peeledEdge[ei]) keptSegs.push_back(G.edges[ei].origSegIdx);
            }
            if (keptSegs.empty()) return result;
            G = buildSubgraph(keptSegs);
        }
    }

    const u32 maxCandidates  = std::max<u32>(30000u, 128u * static_cast<u32>(G.edges.size()));
    const u32 maxCycleVisits = std::max<u32>(1000000u, 4096u * static_cast<u32>(G.nodes.size()));
    const u32 maxSearchNodes = std::max<u32>(30000u, 64u * static_cast<u32>(G.edges.size()));

    std::vector<ExCandidate> S;
    std::unordered_set<std::string> seenKeys;

    auto addCandidate = [&](std::vector<std::vector<u32>> loops, bool planar, f64 area) {
        if (loops.empty()) return;
        for (const auto& lp : loops) if (lp.size() < 2u) return;
        if (!planar) {
            if (loops.size() != 1u) return;
            const u32 eff = effectiveLoopSides(G, loops[0]);
            if (eff < 2u || eff > 5u) return;
        }
        for (const auto& lp : loops) {
            if (!digonNeighborsValid(G, lp)) return;
        }
        std::vector<u32> eids;
        for (const auto& lp : loops) for (u32 he : lp) eids.push_back(he >> 1u);
        std::vector<u32> sorted = eids;
        std::sort(sorted.begin(), sorted.end());
        if (std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end()) return;
        std::string key;
        key.reserve(sorted.size() * 5u);
        for (u32 id : sorted) { key += std::to_string(id); key.push_back(','); }
        if (!seenKeys.insert(key).second) return;
        if (S.size() >= maxCandidates) return;
        const u32 sides = static_cast<u32>(eids.size());
        S.push_back({std::move(loops), std::move(eids), planar, area, sides, static_cast<f64>(sides) * static_cast<f64>(sides)});
    };

    // Stage 1: Planar clustering + half-edge CCW face extraction + even-odd hole nesting (index.html L2116-2146)
    {
        std::vector<ExPlane> planes;
        struct PlaneGridKey {
            i64 x, y, z;
            bool operator==(const PlaneGridKey&) const = default;
        };
        struct PlaneGridHash {
            size_t operator()(const PlaneGridKey& k) const noexcept {
                u64 h = static_cast<u64>(k.x) * 73856093ull ^ static_cast<u64>(k.y) * 19349663ull ^ static_cast<u64>(k.z) * 83492791ull;
                return static_cast<size_t>(h);
            }
        };
        std::unordered_map<PlaneGridKey, std::vector<u32>, PlaneGridHash> planeGrid;
        std::unordered_map<u32, std::vector<Vec3d>> sampleCache;
        auto getSamples = [&](u32 he) -> std::vector<Vec3d> {
            const u32 eid = he >> 1u;
            auto it = sampleCache.find(eid);
            if (it == sampleCache.end()) {
                it = sampleCache.emplace(eid, G.sampleHalfEdge(2u * eid)).first;
            }
            std::vector<Vec3d> out = it->second;
            if (he & 1u) std::reverse(out.begin(), out.end());
            return out;
        };

        // Check if entire cage lies on a single coordinate axis plane
        const Vec3d p0 = G.edges[0].cp[0];
        bool axisPlane = false;
        for (int axis = 0; axis < 3; ++axis) {
            bool allSame = true;
            const f64 refVal = (axis == 0) ? p0.x : ((axis == 1) ? p0.y : p0.z);
            for (const auto& e : G.edges) {
                for (int k = 0; k < 4; ++k) {
                    const f64 val = (axis == 0) ? e.cp[k].x : ((axis == 1) ? e.cp[k].y : e.cp[k].z);
                    if (val != refVal) { allSame = false; break; }
                }
                if (!allSame) break;
            }
            if (allSame) { axisPlane = true; break; }
        }

        std::array<Vec3d, 8> pairPts{};
        for (u32 v = 0; v < static_cast<u32>(G.adj.size()); ++v) {
            const auto& outHes = G.adj[v];
            bool doneVert = false;
            for (size_t i = 0; i < outHes.size() && !doneVert; ++i) {
                for (size_t j = i + 1u; j < outHes.size(); ++j) {
                    const auto& cpa = G.edges[outHes[i] >> 1u].cp;
                    const auto& cpb = G.edges[outHes[j] >> 1u].cp;
                    for (int k = 0; k < 4; ++k) { pairPts[k] = cpa[k]; pairPts[4 + k] = cpb[k]; }
                    ExPlane pl{};
                    if (!G.fitPlane(pairPts, pl)) continue;
                    if (!planes.empty() &&
                        std::abs(pl.d - planes[0].d) < G.eps &&
                        length(pl.n - planes[0].n) < 1e-8) {
                        planes[0].seeds.push_back(v);
                        if (axisPlane) { doneVert = true; break; }
                        continue;
                    }
                    const PlaneGridKey gk{
                        static_cast<i64>(std::floor(pl.n.x / 1e-6)),
                        static_cast<i64>(std::floor(pl.n.y / 1e-6)),
                        static_cast<i64>(std::floor(pl.n.z / 1e-6))
                    };
                    i32 foundIdx = -1;
                    for (i64 dx = -1; dx <= 1; ++dx) {
                        for (i64 dy = -1; dy <= 1; ++dy) {
                            for (i64 dz = -1; dz <= 1; ++dz) {
                                auto it = planeGrid.find({gk.x + dx, gk.y + dy, gk.z + dz});
                                if (it == planeGrid.end()) continue;
                                for (u32 pi : it->second) {
                                    if ((foundIdx < 0 || static_cast<i32>(pi) < foundIdx) &&
                                        length(pl.n - planes[pi].n) < 1e-8 &&
                                        std::abs(pl.d - planes[pi].d) < G.eps) {
                                        foundIdx = static_cast<i32>(pi);
                                    }
                                }
                            }
                        }
                    }
                    if (foundIdx < 0) {
                        pl.order = static_cast<u32>(planes.size());
                        foundIdx = static_cast<i32>(pl.order);
                        planes.push_back(std::move(pl));
                        planeGrid[gk].push_back(static_cast<u32>(foundIdx));
                    }
                    planes[foundIdx].seeds.push_back(v);
                    if (axisPlane) { doneVert = true; break; }
                }
            }
        }

        for (auto& pl : planes) {
            std::sort(pl.seeds.begin(), pl.seeds.end());
            pl.seeds.erase(std::unique(pl.seeds.begin(), pl.seeds.end()), pl.seeds.end());

            std::vector<u32> planeEdges;
            std::unordered_set<u32> visitedEdges;
            std::unordered_map<u32, std::vector<u32>> padj;
            std::vector<u32> stack = pl.seeds;
            std::unordered_set<u32> visitedVerts(pl.seeds.begin(), pl.seeds.end());
            while (!stack.empty()) {
                const u32 v = stack.back(); stack.pop_back();
                for (u32 he : G.adj[v]) {
                    const u32 eid = he >> 1u;
                    if (!visitedEdges.insert(eid).second) continue;
                    const auto& e = G.edges[eid];
                    bool onPlane = true;
                    for (int k = 0; k < 4; ++k) {
                        if (std::abs(dot(pl.n, e.cp[k]) - pl.d) > G.eps) { onPlane = false; break; }
                    }
                    if (!onPlane) continue;
                    planeEdges.push_back(eid);
                    padj[e.a].push_back(2u * eid);
                    padj[e.b].push_back(2u * eid + 1u);
                    if (visitedVerts.insert(e.a).second) stack.push_back(e.a);
                    if (visitedVerts.insert(e.b).second) stack.push_back(e.b);
                }
            }
            if (planeEdges.size() < 2u) continue;

            // Sort outgoing half-edges CCW around each vertex by exact cubic derivative (angle, bend)
            struct DirKey { f64 angle; f64 bend; };
            std::unordered_map<u32, DirKey> dirKeys;
            auto calcDirKey = [&](u32 he) -> DirKey {
                const auto& cp = G.edges[he >> 1u].cp;
                Vec2d l[4];
                for (int k = 0; k < 4; ++k) l[k] = pl.project((he & 1u) ? cp[3 - k] : cp[k]);
                const Vec2d u0 = l[1] - l[0];
                const Vec2d u1 = l[2] - l[0];
                const Vec2d u2 = l[3] - l[0];
                const Vec2d h[3] = {
                    u0 * 3.0,
                    (u1 - u0 * 2.0) * 3.0,
                    (u2 - u1 * 3.0) + u0 * 3.0
                };
                int d = -1;
                for (int k = 0; k < 3; ++k) if (length(h[k]) > G.eps) { d = k; break; }
                if (d < 0) return {0.0, 0.0};
                const Vec2d p = h[d];
                Vec2d m = p;
                f64 sc = 1.0;
                for (int k = d + 1; k < 3; ++k) { sc *= 1e-4; m = m + h[k] * sc; }
                f64 ang = std::atan2(p.y, p.x);
                if (std::abs(ang) < 1e-10) ang = 0.0;
                else if (ang < 0.0) ang += 2.0 * kPiD;
                const f64 bend = std::atan2(p.x * m.y - p.y * m.x, dot(p, m));
                return {ang, bend};
            };
            for (auto& [v, hes] : padj) {
                for (u32 he : hes) dirKeys[he] = calcDirKey(he);
                std::sort(hes.begin(), hes.end(), [&](u32 a, u32 b) {
                    const DirKey& ka = dirKeys[a];
                    const DirKey& kb = dirKeys[b];
                    const f64 da = ka.angle - kb.angle;
                    if (std::abs(da) > 1e-9) return da < 0.0;
                    if (ka.bend != kb.bend) return ka.bend < kb.bend;
                    return a < b;
                });
            }

            // Peel planar degree-1 bridge/dangling edges
            std::unordered_map<u32, u32> pdeg;
            std::vector<u32> pstack;
            for (const auto& [v, hes] : padj) {
                pdeg[v] = static_cast<u32>(hes.size());
                if (hes.size() == 1u) pstack.push_back(v);
            }
            std::unordered_set<u32> prunedE;
            while (!pstack.empty()) {
                const u32 v = pstack.back(); pstack.pop_back();
                for (u32 he : padj[v]) {
                    const u32 eid = he >> 1u;
                    if (!prunedE.insert(eid).second) continue;
                    --pdeg[v];
                    const u32 w = G.to(he);
                    if (--pdeg[w] == 1u) pstack.push_back(w);
                }
            }
            for (auto it = padj.begin(); it != padj.end(); ) {
                auto& hes = it->second;
                hes.erase(std::remove_if(hes.begin(), hes.end(), [&](u32 he) { return prunedE.contains(he >> 1u); }), hes.end());
                if (hes.empty()) it = padj.erase(it);
                else ++it;
            }
            if (padj.empty()) continue;

            // Connected components in plane & simple-cycle flags
            std::vector<u32> vertsSorted;
            vertsSorted.reserve(padj.size());
            for (const auto& [v, _] : padj) vertsSorted.push_back(v);
            std::sort(vertsSorted.begin(), vertsSorted.end());
            std::unordered_map<u32, u32> vComp;
            u32 compCount = 0;
            for (u32 v : vertsSorted) {
                if (vComp.contains(v)) continue;
                std::vector<u32> st{v};
                vComp[v] = compCount;
                while (!st.empty()) {
                    const u32 cur = st.back(); st.pop_back();
                    for (u32 he : padj[cur]) {
                        const u32 w = G.to(he);
                        if (!vComp.contains(w)) { vComp[w] = compCount; st.push_back(w); }
                    }
                }
                ++compCount;
            }
            std::vector<u8> compIsSimple(compCount, 1u);
            for (const auto& [v, hes] : padj) {
                if (hes.size() != 2u) compIsSimple[vComp[v]] = 0u;
            }

            // Trace minimal planar faces via CCW half-edge walking
            std::sort(planeEdges.begin(), planeEdges.end());
            std::unordered_set<u32> usedHe;
            struct PlanarRegion {
                std::vector<u32>   loop;
                std::vector<Vec2d> poly;
                f64                area = 0.0;
                u32                comp = 0;
                i32                parentRegion = -1;
            };
            std::vector<PlanarRegion> regions;
            for (u32 eid : planeEdges) {
                if (prunedE.contains(eid)) continue;
                for (u32 startHe : {2u * eid, 2u * eid + 1u}) {
                    if (usedHe.contains(startHe)) continue;
                    std::vector<u32> loop;
                    u32 cur = startHe;
                    while (!usedHe.contains(cur)) {
                        usedHe.insert(cur);
                        loop.push_back(cur);
                        const auto& hes = padj[G.to(cur)];
                        const u32 opp = cur ^ 1u;
                        auto it = std::find(hes.begin(), hes.end(), opp);
                        if (it == hes.end()) { cur = kInvalidU32; break; }
                        const size_t idx = static_cast<size_t>(it - hes.begin());
                        cur = hes[(idx + hes.size() - 1u) % hes.size()];
                    }
                    if (cur != startHe || loop.size() < 2u) continue;
                    std::unordered_set<u32> eSet;
                    bool simpleEdges = true;
                    for (u32 he : loop) if (!eSet.insert(he >> 1u).second) { simpleEdges = false; break; }
                    if (!simpleEdges) continue;

                    std::vector<Vec2d> poly;
                    for (u32 he : loop) {
                        const auto pts3 = getSamples(he);
                        for (size_t k = 0; k + 1u < pts3.size(); ++k) poly.push_back(pl.project(pts3[k]));
                    }
                    const f64 area = polySignedArea2D(poly);
                    if (area > G.eps * G.eps) {
                        regions.push_back({std::move(loop), std::move(poly), area, vComp[G.from(startHe)], -1});
                    }
                }
            }

            // Even-odd hole nesting across simple-cycle components
            std::vector<u32> simpleIndices;
            for (u32 ri = 0; ri < static_cast<u32>(regions.size()); ++ri) {
                if (compIsSimple[regions[ri].comp]) simpleIndices.push_back(ri);
            }
            std::vector<std::vector<u32>> children(regions.size());
            for (u32 ri : simpleIndices) {
                f64 bestArea = std::numeric_limits<f64>::infinity();
                i32 bestParent = -1;
                for (u32 ci : simpleIndices) {
                    if (regions[ci].comp == regions[ri].comp) continue;
                    if (regions[ci].area <= regions[ri].area || regions[ci].area >= bestArea) continue;
                    if (polyStrictlyContains(regions[ci].poly, regions[ri].poly, G.eps)) {
                        bestArea = regions[ci].area;
                        bestParent = static_cast<i32>(ci);
                    }
                }
                regions[ri].parentRegion = bestParent;
                if (bestParent >= 0) children[bestParent].push_back(ri);
            }
            for (u32 ri = 0; ri < static_cast<u32>(regions.size()); ++ri) {
                u32 depth = 0;
                for (i32 p = regions[ri].parentRegion; p >= 0; p = regions[p].parentRegion) ++depth;
                if (depth & 1u) continue;
                std::vector<std::vector<u32>> cellLoops;
                cellLoops.push_back(regions[ri].loop);
                f64 netArea = regions[ri].area;
                for (u32 hi : children[ri]) {
                    cellLoops.push_back(reverseHalfLoop(regions[hi].loop));
                    netArea -= regions[hi].area;
                }
                addCandidate(std::move(cellLoops), true, netArea);
            }
        }
    }

    // Check planar-shell shortcut before running Stage 2 spatial DFS (index.html L2146)
    bool allGraphPlanar = false;
    {
        std::vector<Vec3d> allCp;
        allCp.reserve(G.edges.size() * 4u);
        for (const auto& e : G.edges) for (int k = 0; k < 4; ++k) allCp.push_back(e.cp[k]);
        ExPlane dummy{};
        allGraphPlanar = G.fitPlane(allCp, dummy);
    }
    std::vector<u32> shortcutChosen;
    bool shortcutValid = false;
    if (!allGraphPlanar && !S.empty()) {
        bool lim = false;
        shortcutValid = solveClosedShell(G, S, maxSearchNodes, false, shortcutChosen, lim) && !lim;
    }

    // Stage 2: Spatial chordless cycle search (index.html L2146-2151)
    if (!allGraphPlanar && !shortcutValid) {
        std::vector<std::unordered_set<u32>> neighbors(G.nodes.size());
        for (size_t v = 0; v < G.adj.size(); ++v) {
            for (u32 he : G.adj[v]) neighbors[v].insert(G.to(he));
        }
        u32 visits = 0u;
        bool aborted = false;
        std::vector<u8> inPathVert(G.nodes.size(), 0u);
        std::vector<u8> inPathEdge(G.edges.size(), 0u);
        std::vector<u32> pathVerts;
        std::vector<u32> pathHes;

        for (u32 m = 0; m < static_cast<u32>(G.adj.size()) && !aborted; ++m) {
            inPathVert[m] = 1u;
            pathVerts = {m};
            pathHes.clear();

            auto dfs = [&](auto& self, u32 curV) -> void {
                if (++visits > maxCycleVisits) { aborted = true; return; }
                for (u32 he : G.adj[curV]) {
                    if (aborted) return;
                    const u32 nxt = G.to(he);
                    const u32 eid = he >> 1u;
                    if (inPathEdge[eid] || nxt < m) continue;
                    if (pathHes.size() >= 2u && neighbors[curV].contains(m) && nxt != m) continue;

                    if (nxt == m) {
                        if (pathHes.empty() || pathHes[0] >= (he ^ 1u)) continue;
                        std::vector<u32> cyc = pathHes;
                        cyc.push_back(he);
                        if (effectiveLoopSides(G, cyc) > 5u) continue;
                        if (loopHasChord(G, cyc)) continue;

                        std::vector<Vec3d> cycPts;
                        cycPts.reserve(cyc.size() * 4u);
                        for (u32 che : cyc) for (int k = 0; k < 4; ++k) cycPts.push_back(G.edges[che >> 1u].cp[k]);
                        ExPlane pl{};
                        if (G.fitPlane(cycPts, pl)) {
                            if (cyc.size() <= 5u) {
                                bool hasBranchOnPlane = false;
                                for (u32 che : cyc) {
                                    u32 coplanarCnt = 0;
                                    for (u32 nhe : G.adj[G.from(che)]) {
                                        const auto& e = G.edges[nhe >> 1u];
                                        bool onP = true;
                                        for (int k = 0; k < 4; ++k) if (std::abs(dot(pl.n, e.cp[k]) - pl.d) > G.eps) { onP = false; break; }
                                        if (onP) ++coplanarCnt;
                                    }
                                    if (coplanarCnt > 2u) { hasBranchOnPlane = true; break; }
                                }
                                if (hasBranchOnPlane) {
                                    std::vector<Vec2d> poly;
                                    for (u32 che : cyc) {
                                        const auto pts3 = G.sampleHalfEdge(che);
                                        for (size_t k = 0; k + 1u < pts3.size(); ++k) poly.push_back(pl.project(pts3[k]));
                                    }
                                    const f64 area = std::abs(polySignedArea2D(poly));
                                    if (area > G.eps * G.eps) addCandidate({std::move(cyc)}, true, area);
                                }
                            }
                        } else {
                            addCandidate({std::move(cyc)}, false, 0.0);
                        }
                        continue;
                    }

                    if (pathHes.size() >= 31u || inPathVert[nxt]) continue;
                    // Count effective sides along path + he
                    u32 eff = 1u;
                    for (size_t k = 1; k < pathHes.size(); ++k) {
                        if (!G.continues(pathHes[k - 1u], pathHes[k])) ++eff;
                    }
                    if (!pathHes.empty() && !G.continues(pathHes.back(), he)) ++eff;
                    if (eff > 6u) continue;

                    bool hasBackChord = false;
                    for (u32 pv : pathVerts) {
                        if (pv != curV && pv != m && neighbors[nxt].contains(pv)) { hasBackChord = true; break; }
                    }
                    if (hasBackChord) continue;

                    inPathVert[nxt] = 1u;
                    inPathEdge[eid] = 1u;
                    pathVerts.push_back(nxt);
                    pathHes.push_back(he);
                    self(self, nxt);
                    pathHes.pop_back();
                    pathVerts.pop_back();
                    inPathEdge[eid] = 0u;
                    inPathVert[nxt] = 0u;
                }
            };
            dfs(dfs, m);
            inPathVert[m] = 0u;
        }
    }

    // Stage 3: Internal planar partition filter (index.html L2151-2156)
    u32 skippedPartitions = 0u;
    {
        std::vector<std::vector<u32>> eToCands(G.edges.size());
        for (u32 ci = 0; ci < static_cast<u32>(S.size()); ++ci) {
            for (u32 eid : S[ci].edgeIds) eToCands[eid].push_back(ci);
        }
        std::vector<i8> smoothLoopCache(S.size(), -1);
        auto isSmoothLoopCand = [&](u32 ci) -> bool {
            if (smoothLoopCache[ci] >= 0) return smoothLoopCache[ci] != 0;
            bool ok = true;
            for (const auto& lp : S[ci].loops) {
                const size_t L = lp.size();
                for (size_t k = 0; k < L && ok; ++k) {
                    const u32 prev = lp[(k + L - 1u) % L];
                    const u32 cur  = lp[k];
                    const auto& cpa = G.edges[prev >> 1u].cp;
                    const auto& cpb = G.edges[cur >> 1u].cp;
                    const Vec3d hIn  = (prev & 1u) ? (cpa[0] - cpa[1]) : (cpa[3] - cpa[2]);
                    const Vec3d hOut = (cur  & 1u) ? (cpb[2] - cpb[3]) : (cpb[1] - cpb[0]);
                    const f64 la = length(hIn), lb = length(hOut);
                    if (!(la > G.eps && lb > G.eps && dot(hIn, hOut) >= (1.0 - 1e-7) * la * lb)) ok = false;
                }
            }
            smoothLoopCache[ci] = ok ? 1 : 0;
            return ok;
        };

        std::vector<ExCandidate> filtered;
        filtered.reserve(S.size());
        for (u32 ci = 0; ci < static_cast<u32>(S.size()); ++ci) {
            bool isInternalWall = false;
            const auto& cand = S[ci];
            if (cand.planar && !cand.edgeIds.empty()) {
                bool allGe3 = true;
                for (u32 eid : cand.edgeIds) if (eToCands[eid].size() < 3u) { allGe3 = false; break; }
                if (allGe3) {
                    std::vector<Vec3d> pts;
                    pts.reserve(cand.edgeIds.size() * 4u);
                    for (u32 eid : cand.edgeIds) for (int k = 0; k < 4; ++k) pts.push_back(G.edges[eid].cp[k]);
                    ExPlane pl{};
                    if (G.fitPlane(pts, pl)) {
                        std::unordered_map<u32, i8> sideCache;
                        auto sideOf = [&](u32 otherCi) -> i8 {
                            if (auto it = sideCache.find(otherCi); it != sideCache.end()) return it->second;
                            if (isSmoothLoopCand(otherCi)) { sideCache[otherCi] = 0; return 0; }
                            bool pos = false, neg = false;
                            for (u32 eid : S[otherCi].edgeIds) {
                                for (int k = 0; k < 4; ++k) {
                                    const f64 dist = dot(pl.n, G.edges[eid].cp[k]) - pl.d;
                                    if (dist > G.eps) pos = true;
                                    if (dist < -G.eps) neg = true;
                                }
                            }
                            const i8 sgn = (pos && !neg) ? 1 : ((neg && !pos) ? -1 : 0);
                            sideCache[otherCi] = sgn;
                            return sgn;
                        };
                        isInternalWall = true;
                        for (u32 eid : cand.edgeIds) {
                            bool hasPos = false, hasNeg = false;
                            for (u32 otherCi : eToCands[eid]) {
                                if (otherCi == ci) continue;
                                const i8 sgn = sideOf(otherCi);
                                if (sgn == 1) hasPos = true;
                                if (sgn == -1) hasNeg = true;
                            }
                            if (!hasPos || !hasNeg) { isInternalWall = false; break; }
                        }
                    }
                }
            }
            if (isInternalWall) ++skippedPartitions;
            else filtered.push_back(std::move(S[ci]));
        }
        S = std::move(filtered);
    }

    if (S.empty()) return result;

    // Stage 4: Manifold selection & orientation (index.html L2158-2168)
    std::vector<u32> chosen;
    ShellCheckResult orient{};
    if (shortcutValid && skippedPartitions == 0u) {
        chosen = std::move(shortcutChosen);
        orient = checkClosedShell(G, S, chosen);
        if (!orient.valid) orient = checkOpenShell(G, S, chosen);
    } else {
        bool lim = false;
        if (solveClosedShell(G, S, maxSearchNodes, false, chosen, lim) && !lim) {
            orient = checkClosedShell(G, S, chosen);
            if (!orient.valid) orient = checkOpenShell(G, S, chosen);
        } else {
            chosen = solveOpenFallback(G, S, maxSearchNodes);
            orient = checkOpenShell(G, S, chosen);
        }
    }

    // Build oriented cells + apply boundary-edge region filtering (index.html L2159-2164)
    struct OrientedCell {
        SplineCell       cell;
        std::vector<u32> edgeIds;
    };
    std::vector<OrientedCell> cellsOut;
    cellsOut.reserve(chosen.size());
    for (size_t idx = 0; idx < chosen.size(); ++idx) {
        const auto& cand = S[chosen[idx]];
        const bool fl = (orient.valid && idx < orient.flip.size() && orient.flip[idx] == 1);
        OrientedCell oc{};
        oc.edgeIds = cand.edgeIds;
        oc.cell.loops.reserve(cand.loops.size());
        for (const auto& lp : cand.loops) {
            const auto orientedHe = fl ? reverseHalfLoop(lp) : lp;
            std::vector<SplineCellEdgeRef> refLp;
            refLp.reserve(orientedHe.size());
            for (u32 he : orientedHe) {
                refLp.push_back({G.edges[he >> 1u].origSegIdx, (he & 1u) != 0u});
            }
            oc.cell.loops.push_back(std::move(refLp));
        }
        cellsOut.push_back(std::move(oc));
    }

    // Boundary-edge region filtering: keep largest non-boundary region per full component when boundary edges split it
    bool anyBoundary = false;
    for (const auto& e : G.edges) if (e.boundary) { anyBoundary = true; break; }
    std::vector<u8> keepCell(cellsOut.size(), 1u);
    if (anyBoundary && cellsOut.size() > 1u) {
        std::unordered_map<u32, std::vector<u32>> eToCell;
        for (u32 ci = 0; ci < static_cast<u32>(cellsOut.size()); ++ci) {
            for (u32 eid : cellsOut[ci].edgeIds) eToCell[eid].push_back(ci);
        }
        std::vector<std::vector<u32>> adjNoB(cellsOut.size()), adjAll(cellsOut.size());
        for (const auto& [eid, clist] : eToCell) {
            for (u32 a : clist) {
                for (u32 b : clist) {
                    if (a == b) continue;
                    adjAll[a].push_back(b);
                    if (!G.edges[eid].boundary) adjNoB[a].push_back(b);
                }
            }
        }
        std::vector<u8> visR(cellsOut.size(), 0u);
        std::vector<std::vector<u32>> regions;
        for (u32 i = 0; i < static_cast<u32>(cellsOut.size()); ++i) {
            if (visR[i]) continue;
            std::vector<u32> reg, st{i};
            visR[i] = 1u;
            while (!st.empty()) {
                const u32 u = st.back(); st.pop_back();
                reg.push_back(u);
                for (u32 v : adjNoB[u]) if (!visR[v]) { visR[v] = 1u; st.push_back(v); }
            }
            regions.push_back(std::move(reg));
        }
        std::vector<i32> fullComp(cellsOut.size(), -1);
        i32 fullCnt = 0;
        for (u32 i = 0; i < static_cast<u32>(cellsOut.size()); ++i) {
            if (fullComp[i] >= 0) continue;
            std::vector<u32> st{i};
            fullComp[i] = fullCnt;
            while (!st.empty()) {
                const u32 u = st.back(); st.pop_back();
                for (u32 v : adjAll[u]) if (fullComp[v] < 0) { fullComp[v] = fullCnt; st.push_back(v); }
            }
            ++fullCnt;
        }
        for (i32 fc = 0; fc < fullCnt; ++fc) {
            std::vector<size_t> compRegs;
            for (size_t ri = 0; ri < regions.size(); ++ri) {
                if (fullComp[regions[ri][0]] == fc) compRegs.push_back(ri);
            }
            if (compRegs.size() < 2u) continue;
            std::sort(compRegs.begin(), compRegs.end(), [&](size_t a, size_t b) { return regions[a].size() > regions[b].size(); });
            const bool uniqueLargest = regions[compRegs[0]].size() > regions[compRegs[1]].size();
            for (size_t idx = (uniqueLargest ? 1u : 0u); idx < compRegs.size(); ++idx) {
                for (u32 ci : regions[compRegs[idx]]) keepCell[ci] = 0u;
            }
        }
    }

    result.reserve(cellsOut.size());
    for (size_t i = 0; i < cellsOut.size(); ++i) {
        if (keepCell[i]) result.push_back(std::move(cellsOut[i].cell));
    }
    return result;
}

} // namespace cell_extract

std::vector<SplineCell> resolveFallbackCells(const SplineCageData& cage) {
    return cell_extract::extractCellsFromCage(cage);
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

struct OrgEdgeCD {
    Vec3f d0{};
    Vec3f d1{};
};

inline void orgShiftEdge(const Vec3f c[4], Vec3f refP, Vec3f outPts[4]) {
    outPts[0] = c[0] - refP;
    outPts[1] = c[1] - refP;
    outPts[2] = c[2] - refP;
    outPts[3] = c[3] - refP;
}

inline Vec3f orgLoadB0(const Vec3f cPrev[4], const Vec3f cCur[4]) {
    const Vec3f p0  = cCur[0];
    const Vec3f raw = cPrev[2] - p0;
    const Vec3f ch  = cPrev[0] - p0;
    return length(raw) > 1e-6f * std::max(1e-12f, length(ch)) ? raw : (ch * (1.0f / 3.0f));
}

inline Vec3f orgLoadB3(const Vec3f cCur[4], const Vec3f cNext[4]) {
    const Vec3f p3  = cCur[3];
    const Vec3f raw = cNext[1] - p3;
    const Vec3f ch  = cNext[3] - p3;
    return length(raw) > 1e-6f * std::max(1e-12f, length(ch)) ? raw : (ch * (1.0f / 3.0f));
}

inline OrgEdgeCD orgEdgeCDQuad(const Vec3f cPrev[4], const Vec3f cCur[4], const Vec3f cNext[4], const Vec3f cOpp[4]) {
    const Vec3f p0 = cCur[0], p1 = cCur[1], p2 = cCur[2], p3 = cCur[3];
    const f32 ch   = std::max(1e-12f, length(p3 - p0));
    const Vec3f a0 = p1 - p0, a1 = p2 - p1, a3 = p3 - p2;
    const Vec3f t0Fallback = length(p2 - p0) > 1e-6f * ch ? (p2 - p0) : (p3 - p0);
    const Vec3f t3Fallback = length(p3 - p1) > 1e-6f * ch ? (p3 - p1) : (p3 - p0);
    const Vec3f T0 = safeUnit(length(a0) > 1e-6f * ch ? a0 : t0Fallback);
    const Vec3f T3 = safeUnit(length(a3) > 1e-6f * ch ? a3 : t3Fallback);

    const Vec3f b0 = orgLoadB0(cPrev, cCur);
    const Vec3f b3 = orgLoadB3(cCur, cNext);

    const Vec3f g0Raw = b0 - T0 * dot(b0, T0);
    const f32   h0    = length(g0Raw);
    const Vec3f g0    = h0 > 1e-7f * std::max(1.0f, ch) ? (g0Raw * (1.0f / std::max(h0, 1e-20f))) : Vec3f{0, 0, 0};
    const Vec3f g3Raw = b3 - T3 * dot(b3, T3);
    const f32   h3    = length(g3Raw);
    const Vec3f g3    = h3 > 1e-7f * std::max(1.0f, ch) ? (g3Raw * (1.0f / std::max(h3, 1e-20f))) : Vec3f{0, 0, 0};

    const f32  a0Len = length(a0), a3Len = length(a3);
    const bool hasA0 = a0Len > 1e-6f * std::max(1.0f, ch);
    const bool hasA3 = a3Len > 1e-6f * std::max(1.0f, ch);
    const f32  k0    = hasA0 ? (dot(b0, T0) / std::max(a0Len, 1e-20f)) : 0.0f;
    const f32  k3    = hasA3 ? (dot(b3, T3) / std::max(a3Len, 1e-20f)) : 0.0f;
    const Vec3f res0 = hasA0 ? Vec3f{0, 0, 0} : (T0 * dot(b0, T0));
    const Vec3f res3 = hasA3 ? Vec3f{0, 0, 0} : (T3 * dot(b3, T3));

    const f32 hLin = 0.5f * (h0 + h3);
    f32 hm = hLin;
    if (h0 > 1e-7f * std::max(1.0f, ch) && h3 > 1e-7f * std::max(1.0f, ch)) {
        const Vec3f ch0 = cOpp[3] - p0;
        const Vec3f ch1 = cOpp[0] - p3;
        const Vec3f chM = bezEval(cOpp[0], cOpp[1], cOpp[2], cOpp[3], 0.5f) - bezEval(p0, p1, p2, p3, 0.5f);
        const Vec3f gMid = safeUnit(g0 + g3);
        if (length(gMid) > 0.5f) {
            auto idealSpd = [](Vec3f cVec, Vec3f dir) -> f32 {
                const f32 Lc = length(cVec);
                if (Lc < 1e-12f) return 0.0f;
                const f32 dp = std::clamp(dot(dir, cVec) / Lc, 0.0f, 1.0f);
                return (2.0f * Lc) / (1.0f + dp);
            };
            const f32 id0 = idealSpd(ch0, safeUnit(b0)) * (1.0f / 3.0f);
            const f32 id1 = idealSpd(ch1, safeUnit(b3)) * (1.0f / 3.0f);
            const f32 idM = idealSpd(chM, gMid) * (1.0f / 3.0f);
            const f32 tau0 = (id0 > 1e-6f) ? std::clamp(length(b0) / std::max(id0, 1e-12f), 0.1f, 2.5f) : 1.0f;
            const f32 tau1 = (id1 > 1e-6f) ? std::clamp(length(b3) / std::max(id1, 1e-12f), 0.1f, 2.5f) : 1.0f;
            const f32 hTarget = 0.5f * (tau0 + tau1) * idM;
            hm = std::clamp(2.0f * hTarget - hLin, 0.25f * hLin, 3.0f * std::max(h0, h3));
        }
    }

    OrgEdgeCD cd{};
    cd.d0 = (a1 * (2.0f * k0) + a0 * k3 + g0 * (2.0f * hm) + g3 * h0 + res0 * 2.0f + res3) * (1.0f / 3.0f);
    cd.d1 = (a3 * k0 + a1 * (2.0f * k3) + g0 * h3 + g3 * (2.0f * hm) + res0 + res3 * 2.0f) * (1.0f / 3.0f);
    return cd;
}

inline OrgEdgeCD orgEdgeCD(const Vec3f cPrev[4], const Vec3f cCur[4], const Vec3f cNext[4]) {
    const Vec3f p0 = cCur[0], p1 = cCur[1], p2 = cCur[2], p3 = cCur[3];
    const f32 ch   = std::max(1e-12f, length(p3 - p0));
    const Vec3f a0 = p1 - p0, a1 = p2 - p1, a3 = p3 - p2;
    const Vec3f t0Fallback = length(p2 - p0) > 1e-6f * ch ? (p2 - p0) : (p3 - p0);
    const Vec3f t3Fallback = length(p3 - p1) > 1e-6f * ch ? (p3 - p1) : (p3 - p0);
    const Vec3f T0 = safeUnit(length(a0) > 1e-6f * ch ? a0 : t0Fallback);
    const Vec3f T3 = safeUnit(length(a3) > 1e-6f * ch ? a3 : t3Fallback);

    const Vec3f b0 = orgLoadB0(cPrev, cCur);
    const Vec3f b3 = orgLoadB3(cCur, cNext);

    const Vec3f g0Raw = b0 - T0 * dot(b0, T0);
    const f32   h0    = length(g0Raw);
    const Vec3f g0    = h0 > 1e-7f * std::max(1.0f, ch) ? (g0Raw * (1.0f / std::max(h0, 1e-20f))) : Vec3f{0, 0, 0};
    const Vec3f g3Raw = b3 - T3 * dot(b3, T3);
    const f32   h3    = length(g3Raw);
    const Vec3f g3    = h3 > 1e-7f * std::max(1.0f, ch) ? (g3Raw * (1.0f / std::max(h3, 1e-20f))) : Vec3f{0, 0, 0};

    const f32  a0Len = length(a0), a3Len = length(a3);
    const bool hasA0 = a0Len > 1e-6f * std::max(1.0f, ch);
    const bool hasA3 = a3Len > 1e-6f * std::max(1.0f, ch);
    const f32  k0    = hasA0 ? (dot(b0, T0) / std::max(a0Len, 1e-20f)) : 0.0f;
    const f32  k3    = hasA3 ? (dot(b3, T3) / std::max(a3Len, 1e-20f)) : 0.0f;
    const Vec3f res0 = hasA0 ? Vec3f{0, 0, 0} : (T0 * dot(b0, T0));
    const Vec3f res3 = hasA3 ? Vec3f{0, 0, 0} : (T3 * dot(b3, T3));

    OrgEdgeCD cd{};
    cd.d0 = (a1 * (2.0f * k0) + a0 * k3 + g0 * h0 + g3 * h0 + g0 * h3 + res0 * 2.0f + res3) * (1.0f / 3.0f);
    cd.d1 = (a3 * k0 + a1 * (2.0f * k3) + g3 * h0 + g0 * h3 + g3 * h3 + res0 + res3 * 2.0f) * (1.0f / 3.0f);
    return cd;
}

SurfSample evalOrgQuadCpu(const Vec3f raw0[4], const Vec3f raw1[4], const Vec3f raw2[4], const Vec3f raw3[4], f32 uIn, f32 vIn, f32 flipSign) {
    const Vec3f refP = raw0[0];
    Vec3f c0[4], c1[4], c2[4], c3[4];
    orgShiftEdge(raw0, refP, c0);
    orgShiftEdge(raw1, refP, c1);
    orgShiftEdge(raw2, refP, c2);
    orgShiftEdge(raw3, refP, c3);

    const OrgEdgeCD cd0 = orgEdgeCDQuad(c3, c0, c1, c2);
    const OrgEdgeCD cd1 = orgEdgeCDQuad(c0, c1, c2, c3);
    const OrgEdgeCD cd2 = orgEdgeCDQuad(c1, c2, c3, c0);
    const OrgEdgeCD cd3 = orgEdgeCDQuad(c2, c3, c0, c1);

    const Vec3f p00 = c0[0], p10 = c0[1], p20 = c0[2];
    const Vec3f p30 = c1[0], p31 = c1[1], p32 = c1[2];
    const Vec3f p33 = c2[0], p23 = c2[1], p13 = c2[2];
    const Vec3f p03 = c3[0], p02 = c3[1], p01 = c3[2];

    const Vec3f d10 = cd0.d0, d20 = cd0.d1;
    const Vec3f d11 = cd1.d0, d21 = cd1.d1;
    const Vec3f d12 = cd2.d0, d22 = cd2.d1;
    const Vec3f d13 = cd3.d0, d23 = cd3.d1;

    const Vec3f f11v = p10 + d10, f21v = p20 + d20;
    const Vec3f f21u = p31 + d11, f22u = p32 + d21;
    const Vec3f f22v = p23 + d12, f12v = p13 + d22;
    const Vec3f f12u = p02 + d13, f11u = p01 + d23;

    const f32 u = std::clamp(uIn, 0.0f, 1.0f);
    const f32 v = std::clamp(vIn, 0.0f, 1.0f);
    const f32 um = 1.0f - u, vm = 1.0f - v;
    const f32 bu0 = um * um * um, bu1 = 3.0f * um * um * u, bu2 = 3.0f * um * u * u, bu3 = u * u * u;
    const f32 bv0 = vm * vm * vm, bv1 = 3.0f * vm * vm * v, bv2 = 3.0f * vm * v * v, bv3 = v * v * v;
    const f32 dbu0 = -3.0f * um * um, dbu1 = 3.0f * um * (1.0f - 3.0f * u), dbu2 = 3.0f * u * (2.0f - 3.0f * u), dbu3 = 3.0f * u * u;
    const f32 dbv0 = -3.0f * vm * vm, dbv1 = 3.0f * vm * (1.0f - 3.0f * v), dbv2 = 3.0f * v * (2.0f - 3.0f * v), dbv3 = 3.0f * v * v;

    const f32 s00 = std::max(u + v, 1e-12f);
    const f32 s10 = std::max(um + v, 1e-12f);
    const f32 s11 = std::max(um + vm, 1e-12f);
    const f32 s01 = std::max(u + vm, 1e-12f);

    const Vec3f q11 = (f11v * u + f11u * v) * (1.0f / s00);
    const Vec3f q21 = (f21v * um + f21u * v) * (1.0f / s10);
    const Vec3f q22 = (f22v * um + f22u * vm) * (1.0f / s11);
    const Vec3f q12 = (f12v * u + f12u * vm) * (1.0f / s01);

    const Vec3f row0 = p00 * bu0 + p10 * bu1 + p20 * bu2 + p30 * bu3;
    const Vec3f row1 = p01 * bu0 + q11 * bu1 + q21 * bu2 + p31 * bu3;
    const Vec3f row2 = p02 * bu0 + q12 * bu1 + q22 * bu2 + p32 * bu3;
    const Vec3f row3 = p03 * bu0 + p13 * bu1 + p23 * bu2 + p33 * bu3;
    const Vec3f pos  = refP + row0 * bv0 + row1 * bv1 + row2 * bv2 + row3 * bv3;

    Vec3f du{0, 0, 0}, dv{0, 0, 0};
    if (v <= 1e-6f) {
        du = bezDeriv(p00, p10, p20, p30, u);
        dv = bezEval(orgLoadB0(c3, c0), d10, d20, orgLoadB3(c0, c1), u) * 3.0f;
    } else if (v >= 1.0f - 1e-6f) {
        du = bezDeriv(p03, p13, p23, p33, u);
        dv = bezEval(orgLoadB3(c2, c3), d22, d12, orgLoadB0(c1, c2), u) * -3.0f;
    } else if (u <= 1e-6f) {
        dv = bezDeriv(p00, p01, p02, p03, v);
        du = bezEval(orgLoadB3(c3, c0), d23, d13, orgLoadB0(c2, c3), v) * 3.0f;
    } else if (u >= 1.0f - 1e-6f) {
        dv = bezDeriv(p30, p31, p32, p33, v);
        du = bezEval(orgLoadB0(c0, c1), d11, d21, orgLoadB3(c1, c2), v) * -3.0f;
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
    return {pos, safeNorm(cross(du, dv)) * flipSign};
}

inline Vec3f evalOrgTriPosRawCpu(const Vec3f c0[4], const Vec3f c1[4], const Vec3f c2[4],
                                 const OrgEdgeCD& cd0, const OrgEdgeCD& cd1, const OrgEdgeCD& cd2, f32 w1, f32 w2) {
    const f32 w0 = std::max(0.0f, 1.0f - w1 - w2);
    const Vec3f p300 = c0[0], p210 = c0[1], p120 = c0[2];
    const Vec3f p030 = c1[0], p021 = c1[1], p012 = c1[2];
    const Vec3f p003 = c2[0], p102 = c2[1], p201 = c2[2];

    const Vec3f c0a = ((p210 + cd0.d0) * 3.0f - p201) * 0.5f;
    const Vec3f c0b = ((p120 + cd0.d1) * 3.0f - p021) * 0.5f;
    const Vec3f c1a = ((p021 + cd1.d0) * 3.0f - p120) * 0.5f;
    const Vec3f c1b = ((p012 + cd1.d1) * 3.0f - p102) * 0.5f;
    const Vec3f c2a = ((p102 + cd2.d0) * 3.0f - p012) * 0.5f;
    const Vec3f c2b = ((p201 + cd2.d1) * 3.0f - p210) * 0.5f;

    const Vec3f C0 = (c0a * w0 + c0b * w1) * (1.0f / std::max(w0 + w1, 1e-12f));
    const Vec3f C1 = (c1a * w1 + c1b * w2) * (1.0f / std::max(w1 + w2, 1e-12f));
    const Vec3f C2 = (c2a * w2 + c2b * w0) * (1.0f / std::max(w2 + w0, 1e-12f));
    const f32 W0 = (w0 * w1) * (w0 * w1);
    const f32 W1 = (w1 * w2) * (w1 * w2);
    const f32 W2 = (w2 * w0) * (w2 * w0);
    const f32 Wsum = W0 + W1 + W2;
    const Vec3f C = (Wsum > 1e-24f)
        ? ((C0 * W0 + C1 * W1 + C2 * W2) * (1.0f / std::max(Wsum, 1e-24f)))
        : ((c0a + c0b + c1a + c1b + c2a + c2b) * (1.0f / 6.0f));

    const f32 w02 = w0 * w0, w12 = w1 * w1, w22 = w2 * w2;
    return p300 * (w02 * w0) + p030 * (w12 * w1) + p003 * (w22 * w2)
         + (p210 * (w02 * w1) + p120 * (w0 * w12) + p021 * (w12 * w2)
          + p012 * (w1 * w22) + p102 * (w22 * w0) + p201 * (w2 * w02)) * 3.0f
         + C * (6.0f * w0 * w1 * w2);
}

SurfSample evalOrgTriCpu(const Vec3f raw0[4], const Vec3f raw1[4], const Vec3f raw2[4], f32 w1In, f32 w2In, f32 flipSign) {
    const Vec3f refP = raw0[0];
    Vec3f c0[4], c1[4], c2[4];
    orgShiftEdge(raw0, refP, c0);
    orgShiftEdge(raw1, refP, c1);
    orgShiftEdge(raw2, refP, c2);
    const OrgEdgeCD cd0 = orgEdgeCD(c2, c0, c1);
    const OrgEdgeCD cd1 = orgEdgeCD(c0, c1, c2);
    const OrgEdgeCD cd2 = orgEdgeCD(c1, c2, c0);

    const f32 w1 = std::max(0.0f, w1In), w2 = std::max(0.0f, w2In), w0 = std::max(0.0f, 1.0f - w1 - w2);
    const Vec3f pos = refP + evalOrgTriPosRawCpu(c0, c1, c2, cd0, cd1, cd2, w1, w2);

    Vec3f n{0, 0, 0};
    if (w2 <= 1e-5f) {
        const Vec3f tU = bezDeriv(c0[0], c0[1], c0[2], c1[0], w1);
        const Vec3f tV = bezEval(orgLoadB0(c2, c0), cd0.d0, cd0.d1, orgLoadB3(c0, c1), w1) * 3.0f;
        n = cross(tU, tV);
    } else if (w0 <= 1e-5f) {
        const Vec3f tU = bezDeriv(c1[0], c1[1], c1[2], c2[0], w2);
        const Vec3f tV = bezEval(orgLoadB0(c0, c1), cd1.d0, cd1.d1, orgLoadB3(c1, c2), w2) * 3.0f;
        n = cross(tU, tV);
    } else if (w1 <= 1e-5f) {
        const Vec3f tU = bezDeriv(c2[0], c2[1], c2[2], c0[0], w0);
        const Vec3f tV = bezEval(orgLoadB0(c1, c2), cd2.d0, cd2.d1, orgLoadB3(c2, c0), w0) * 3.0f;
        n = cross(tU, tV);
    } else {
        const f32 h = std::min(1e-3f, 0.25f * std::min({w0, w1, w2}));
        const Vec3f du = evalOrgTriPosRawCpu(c0, c1, c2, cd0, cd1, cd2, w1 + h, w2)
                       - evalOrgTriPosRawCpu(c0, c1, c2, cd0, cd1, cd2, w1 - h, w2);
        const Vec3f dv = evalOrgTriPosRawCpu(c0, c1, c2, cd0, cd1, cd2, w1, w2 + h)
                       - evalOrgTriPosRawCpu(c0, c1, c2, cd0, cd1, cd2, w1, w2 - h);
        n = cross(du, dv);
    }
    return {pos, safeNorm(n) * flipSign};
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

inline Vec3f evalOrgPentPosCpu(const Vec3f ec[5][4], f32 x, f32 y, Vec3f refP) {
    constexpr f32 scaleL = 1.051462224f;
    constexpr f32 alphaH = 2.472135955f;
    f32 d[5]{};
    f32 minD = 1e9f;
    int minK = 0;
    for (int i = 0; i < 5; ++i) {
        const int j = (i + 1) % 5;
        const f32 ax = kPentVX[i], ay = kPentVY[i], bx = kPentVX[j], by = kPentVY[j];
        d[i] = std::abs(((ay - by) * x + (bx - ax) * y + (ax * by - bx * ay)) * scaleL);
        if (d[i] < minD) { minD = d[i]; minK = i; }
    }
    if (minD < 1e-5f) {
        const f32 dp = d[(minK + 4) % 5], dn = d[(minK + 1) % 5];
        const f32 s = dp / std::max(dp + dn, 1e-12f);
        return bezEval(ec[minK][0], ec[minK][1], ec[minK][2], ec[minK][3], s);
    }
    Vec3f acc{0, 0, 0};
    f32 sumW = 0.0f;
    for (int k = 0; k < 5; ++k) {
        const int prev = (k + 4) % 5, next = (k + 1) % 5;
        const int opp0 = (k + 3) % 5, opp1 = (k + 2) % 5;
        const f32 w = (d[next] * d[next]) * (d[opp1] * d[opp1]) * (d[opp0] * d[opp0]);
        const f32 s = d[prev] / std::max(d[prev] + d[next], 1e-12f);
        const f32 d2 = d[opp1], d3 = d[opp0];
        const f32 h = d[k] / std::max(d[k] + alphaH * (d2 * d3) / std::max(d2 + d3, 1e-12f), 1e-12f);

        Vec3f eCur[4], ePrev[4], eNext[4], eOpp0[4], eOpp1[4];
        orgShiftEdge(ec[k], refP, eCur);
        orgShiftEdge(ec[prev], refP, ePrev);
        orgShiftEdge(ec[next], refP, eNext);
        orgShiftEdge(ec[opp0], refP, eOpp0);
        orgShiftEdge(ec[opp1], refP, eOpp1);
        const OrgEdgeCD cd = orgEdgeCD(ePrev, eCur, eNext);

        const Vec3f A = bezEval(eCur[0], eCur[1], eCur[2], eCur[3], s);
        const Vec3f opP0 = eOpp0[3];
        const Vec3f opP1 = bezEval(eOpp0[0], eOpp0[1], eOpp0[2], opP0, 0.5f);
        const Vec3f opP2 = eOpp0[0];
        const Vec3f opP3 = bezEval(eOpp1[0], eOpp1[1], eOpp1[2], opP2, 0.5f);
        const Vec3f opP4 = eOpp1[0];
        const Vec3f B = lagrange5(opP0, opP1, opP2, opP3, opP4, s);

        const Vec3f chord = B - A;
        const Vec3f rawDA = bezEval(orgLoadB0(ePrev, eCur), cd.d0, cd.d1, orgLoadB3(eCur, eNext), s) * 3.0f;
        const Vec3f dirA  = safeNorm(rawDA);
        const Vec3f dA    = dirA * idealSpeed(chord, dirA);

        const Vec3f dB0  = safeNorm(ePrev[0] - ePrev[1]);
        const Vec3f dB1  = safeNorm(eNext[3] - eNext[2]);
        const Vec3f dirB = safeNorm(mix3(dB0, dB1, s));
        const Vec3f dB   = dirB * idealSpeed(-chord, -dirB);

        const Vec3f Rk = hermiteEval(A, B, dA, dB, h);
        acc = acc + Rk * w;
        sumW += w;
    }
    return refP + acc * (1.0f / std::max(sumW, 1e-24f));
}

SurfSample evalOrgPentCpu(const Vec3f ec[5][4], f32 x, f32 y, f32 flipSign) {
    constexpr f32 scaleL = 1.051462224f;
    const Vec3f refP = ec[0][0];
    f32 d[5]{};
    f32 minD = 1e9f;
    int minK = 0;
    for (int i = 0; i < 5; ++i) {
        const int j = (i + 1) % 5;
        const f32 ax = kPentVX[i], ay = kPentVY[i], bx = kPentVX[j], by = kPentVY[j];
        d[i] = std::abs(((ay - by) * x + (bx - ax) * y + (ax * by - bx * ay)) * scaleL);
        if (d[i] < minD) { minD = d[i]; minK = i; }
    }
    const Vec3f pos = evalOrgPentPosCpu(ec, x, y, refP);
    Vec3f n{0, 0, 0};
    if (minD <= 1e-4f) {
        const int k = minK, prev = (k + 4) % 5, next = (k + 1) % 5;
        const f32 s = d[prev] / std::max(d[prev] + d[next], 1e-12f);
        Vec3f eCur[4], ePrev[4], eNext[4];
        orgShiftEdge(ec[k], refP, eCur);
        orgShiftEdge(ec[prev], refP, ePrev);
        orgShiftEdge(ec[next], refP, eNext);
        const OrgEdgeCD cd = orgEdgeCD(ePrev, eCur, eNext);
        const Vec3f tU = bezDeriv(eCur[0], eCur[1], eCur[2], eCur[3], s);
        const Vec3f tV = bezEval(orgLoadB0(ePrev, eCur), cd.d0, cd.d1, orgLoadB3(eCur, eNext), s) * 3.0f;
        n = cross(tU, tV);
    } else {
        const f32 h = std::min(2e-3f, 0.25f * minD);
        const Vec3f du = evalOrgPentPosCpu(ec, x + h, y, refP) - evalOrgPentPosCpu(ec, x - h, y, refP);
        const Vec3f dv = evalOrgPentPosCpu(ec, x, y + h, refP) - evalOrgPentPosCpu(ec, x, y - h, refP);
        n = cross(du, dv);
    }
    return {pos, safeNorm(n) * flipSign};
}

} // namespace

static bool evaluateSplinePatchInternal(const SplineCageData& inCage,
                                        const SplinePatchOptions& options,
                                        const std::vector<SplineCell>& inCells,
                                        std::span<const u32> subsetCellIds,
                                        CanonicalMesh& outMesh,
                                        std::string* outError) {
    outMesh = CanonicalMesh{};
    outMesh.name = "SplinePatch";
    if (inCells.empty()) {
        if (outError) *outError = "SplinePatch cage contains no resolved cells";
        return false;
    }

    // Normalize non-planar >5-sided cells (e.g. spatial cells whose sides were split by collinear straight vertices)
    // by merging consecutive collinear straight segments so they evaluate cleanly as smooth 2..5-sided patches,
    // matching index.html and rmf_ribbon_plan.cpp.
    SplineCageData workCageStorage;
    std::vector<SplineCell> workCellsStorage;
    const SplineCageData* activeCagePtr = &inCage;
    const std::vector<SplineCell>* activeCellsPtr = &inCells;
    std::vector<std::vector<std::vector<SplineCellEdgeRef>>> cellSideOrigRefs(inCells.size());
    {
        auto isStraightEdgeCpu = [](const SplineCageData& cg, const SplineSegment& seg) -> bool {
            if (seg.a >= cg.vertices.size() || seg.b >= cg.vertices.size()) return false;
            const Vec3d d = cg.vertices[seg.b].pos - cg.vertices[seg.a].pos;
            const f64 ch = length(d);
            if (ch <= 1e-12) return true;
            const f64 tol = 1e-6 * ch;
            if (length(seg.ha) <= tol && length(seg.hb) <= tol) return true;
            const Vec3d dir = d * (1.0 / ch);
            const f64 pa = dot(seg.ha, dir);
            const f64 pb = dot(seg.hb, -dir);
            return length(seg.ha - dir * pa) <= 1e-4 * ch && length(seg.hb + dir * pb) <= 1e-4 * ch && pa >= 0.0 && pb >= 0.0;
        };
        auto cellIsPlanarCpu = [](const SplineCageData& cg, const SplineCell& cell) -> bool {
            std::vector<Vec3d> pts;
            for (const auto& lp : cell.loops) {
                for (const auto& r : lp) {
                    if (r.edge >= cg.segments.size()) continue;
                    const auto& s = cg.segments[r.edge];
                    if (s.a >= cg.vertices.size() || s.b >= cg.vertices.size()) continue;
                    const Vec3d pa = cg.vertices[s.a].pos;
                    const Vec3d pb = cg.vertices[s.b].pos;
                    pts.push_back(pa);
                    pts.push_back(pa + s.ha);
                    pts.push_back(pb + s.hb);
                    pts.push_back(pb);
                }
            }
            if (pts.size() < 4u) return true;
            const Vec3d o = pts[0];
            f64 bestD2 = 0.0;
            Vec3d farP = pts[1];
            for (size_t i = 1; i < pts.size(); ++i) {
                const f64 d2 = dot(pts[i] - o, pts[i] - o);
                if (d2 > bestD2) { bestD2 = d2; farP = pts[i]; }
            }
            const f64 scale = std::sqrt(bestD2);
            if (scale <= 1e-12) return true;
            const Vec3d u = farP - o;
            Vec3d bestN{0.0, 0.0, 0.0};
            f64 bestN2 = 0.0;
            for (size_t i = 1; i < pts.size(); ++i) {
                const Vec3d c = cross(u, pts[i] - o);
                const f64 n2 = dot(c, c);
                if (n2 > bestN2) { bestN2 = n2; bestN = c; }
            }
            if (bestN2 <= 1e-24) return true;
            const Vec3d n = bestN * (1.0 / std::sqrt(bestN2));
            const f64 tol = std::max(1e-5, scale * 1e-4);
            for (size_t i = 1; i < pts.size(); ++i) {
                if (std::abs(dot(pts[i] - o, n)) > tol) return false;
            }
            return true;
        };
        auto ensureWork = [&]() {
            if (activeCagePtr == &inCage) {
                workCageStorage = inCage;
                workCellsStorage = inCells;
                activeCagePtr = &workCageStorage;
                activeCellsPtr = &workCellsStorage;
            }
        };
        for (size_t ci = 0; ci < activeCellsPtr->size(); ++ci) {
            const auto& cellCheck = (*activeCellsPtr)[ci];
            if (cellCheck.loops.size() != 1u || cellCheck.loops[0].size() <= 5u) continue;
            if (cellIsPlanarCpu(*activeCagePtr, cellCheck)) continue;
            ensureWork();
            auto& lp = workCellsStorage[ci].loops[0];
            auto& sideRefs = cellSideOrigRefs[ci];
            sideRefs.resize(lp.size());
            for (size_t k = 0; k < lp.size(); ++k) sideRefs[k] = {lp[k]};
            bool merged = true;
            while (merged && lp.size() > 2u) {
                merged = false;
                for (size_t i = 0; i < lp.size(); ++i) {
                    const size_t j = (i + 1u) % lp.size();
                    const auto& r0 = lp[i];
                    const auto& r1 = lp[j];
                    if (r0.edge >= workCageStorage.segments.size() || r1.edge >= workCageStorage.segments.size()) continue;
                    const auto& s0 = workCageStorage.segments[r0.edge];
                    const auto& s1 = workCageStorage.segments[r1.edge];
                    if (!isStraightEdgeCpu(workCageStorage, s0) || !isStraightEdgeCpu(workCageStorage, s1)) continue;
                    const u32 va  = r0.reversed ? s0.b : s0.a;
                    const u32 vm  = r0.reversed ? s0.a : s0.b;
                    const u32 vm2 = r1.reversed ? s1.b : s1.a;
                    const u32 vb  = r1.reversed ? s1.a : s1.b;
                    if (vm != vm2 || va == vb) continue;
                    const Vec3d pa = workCageStorage.vertices[va].pos;
                    const Vec3d pm = workCageStorage.vertices[vm].pos;
                    const Vec3d pb = workCageStorage.vertices[vb].pos;
                    const Vec3d span = pb - pa;
                    const f64 spanLen = length(span);
                    if (spanLen <= 1e-12 || dot(pm - pa, pb - pm) <= 0.0) continue;
                    if (length(cross(pm - pa, span)) > 1e-6 * spanLen * spanLen) continue;
                    SplineSegment syn{};
                    syn.a = va;
                    syn.b = vb;
                    const u32 synIdx = static_cast<u32>(workCageStorage.segments.size());
                    workCageStorage.segments.push_back(syn);
                    const SplineCellEdgeRef mergedRef{synIdx, false};
                    if (j == 0u) {
                        auto chain = std::move(sideRefs[i]);
                        chain.insert(chain.end(), sideRefs[0].begin(), sideRefs[0].end());
                        sideRefs.pop_back();
                        sideRefs[0] = std::move(chain);
                        lp.pop_back();
                        lp[0] = mergedRef;
                    } else {
                        sideRefs[i].insert(sideRefs[i].end(), sideRefs[j].begin(), sideRefs[j].end());
                        sideRefs.erase(sideRefs.begin() + static_cast<ptrdiff_t>(j));
                        lp[i] = mergedRef;
                        lp.erase(lp.begin() + static_cast<ptrdiff_t>(j));
                    }
                    merged = true;
                    break;
                }
            }
        }
    }
    const SplineCageData& cage = *activeCagePtr;
    const std::vector<SplineCell>& cells = *activeCellsPtr;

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
        // Skip cells with collinearly merged straight sides (they stitch exact per-subsegment chains below).
        for (int iter = 0; iter < 16; ++iter) {
            bool changed = false;
            for (size_t cellIdx = 0; cellIdx < cells.size(); ++cellIdx) {
                if (cellIdx < cellSideOrigRefs.size() && !cellSideOrigRefs[cellIdx].empty()) continue;
                const auto& cell = cells[cellIdx];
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

    const std::vector<bool> flips = computeClosedCellFlips(inCage, inCells);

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
                const bool hasMergedSide = (ci < cellSideOrigRefs.size() && cellSideOrigRefs[ci].size() == 4u);
                if (hasMergedSide) {
                    const auto& origRefs4 = cellSideOrigRefs[ci];
                    auto evalQuadSurf = [&](f32 u, f32 v) -> SurfSample {
                        return isOrganic ? evalOrgQuadCpu(oc0, oc1, oc2, oc3, u, v, flip ? -1.0f : 1.0f)
                                         : evalQuadGregory(pkt, u, v);
                    };
                    auto evalQuadUv = [&](f32 u, f32 v) -> Vec2f {
                        return {
                            (1.0f - u) * (1.0f - v) * cUV[0].x + u * (1.0f - v) * cUV[1].x + u * v * cUV[2].x + (1.0f - u) * v * cUV[3].x,
                            (1.0f - u) * (1.0f - v) * cUV[0].y + u * (1.0f - v) * cUV[1].y + u * v * cUV[2].y + (1.0f - u) * v * cUV[3].y
                        };
                    };
                    std::vector<u8> localSideMask;
                    std::vector<u32> localVerts;
                    auto addLocalVert = [&](const SurfSample& s, Vec2f uv, u8 sm) -> u32 {
                        const u32 li = static_cast<u32>(localVerts.size());
                        localVerts.push_back(pushVertex(s, uv, sm != 0u));
                        localSideMask.push_back(sm);
                        return li;
                    };
                    auto emitLocalTri = [&](u32 la, u32 lb, u32 lc) {
                        const u8 ma = localSideMask[la], mb = localSideMask[lb], mc = localSideMask[lc];
                        u8 ef = 0u;
                        if ((mb & mc) != 0u) ef |= 1u; // bc
                        if ((mc & ma) != 0u) ef |= 2u; // ca
                        if ((ma & mb) != 0u) ef |= 4u; // ab
                        emitTri(localVerts[la], localVerts[lb], localVerts[lc], flip, ef);
                    };
                    auto stitchLocal = [&](const std::vector<u32>& oA, const std::vector<f32>& oT,
                                           const std::vector<u32>& iA, const std::vector<f32>& iT) {
                        size_t i = 0, j = 0;
                        const size_t oMax = oA.size() - 1, iMax = iA.size() - 1;
                        while (i < oMax || j < iMax) {
                            bool advO = false;
                            if (j == iMax) advO = true;
                            else if (i < oMax) {
                                const f32 midO = 0.5f * (oT[i] + oT[i + 1]);
                                const f32 midI = 0.5f * (iT[j] + iT[j + 1]);
                                advO = (midO <= midI + 1e-6f);
                            }
                            if (advO) { emitLocalTri(oA[i], oA[i + 1], iA[j]); ++i; }
                            else      { emitLocalTri(oA[i], iA[j + 1], iA[j]); ++j; }
                        }
                    };
                    const u32 ca[4] = {
                        addLocalVert({evalCanonicalEdgePos(origRefs4[0].front(), 0u, 1u), evalQuadSurf(0.0f, 0.0f).norm}, cUV[0], (1u << 0) | (1u << 3)),
                        addLocalVert({evalCanonicalEdgePos(origRefs4[1].front(), 0u, 1u), evalQuadSurf(1.0f, 0.0f).norm}, cUV[1], (1u << 0) | (1u << 1)),
                        addLocalVert({evalCanonicalEdgePos(origRefs4[2].front(), 0u, 1u), evalQuadSurf(1.0f, 1.0f).norm}, cUV[2], (1u << 1) | (1u << 2)),
                        addLocalVert({evalCanonicalEdgePos(origRefs4[3].front(), 0u, 1u), evalQuadSurf(0.0f, 1.0f).norm}, cUV[3], (1u << 2) | (1u << 3)),
                    };
                    auto buildChain = [&](u32 sideIdx, u32 c0, u32 c1, u8 sideBit, auto uvFn) {
                        std::vector<u32> a{ca[c0]};
                        std::vector<f32> t{0.0f};
                        const auto& refs = origRefs4[sideIdx];
                        if (refs.size() > 1u) {
                            const Vec3f pfA = evalCanonicalEdgePos(refs.front(), 0u, 1u);
                            const Vec3f pfB = evalCanonicalEdgePos(refs.back(), 1u, 1u);
                            const Vec3d pa{pfA.x, pfA.y, pfA.z}, pb{pfB.x, pfB.y, pfB.z};
                            const Vec3d chord = pb - pa;
                            const f64 len2 = std::max(dot(chord, chord), 1e-24);
                            for (size_t ri = 0; ri < refs.size(); ++ri) {
                                const auto& origR = refs[ri];
                                const u32 sub = edgeSub(origR.edge);
                                const u32 kStart = (ri == 0u) ? 1u : 0u;
                                for (u32 k = kStart; k < sub; ++k) {
                                    const Vec3f pExact = evalCanonicalEdgePos(origR, k, sub);
                                    const Vec3d pD{pExact.x, pExact.y, pExact.z};
                                    const f32 s = static_cast<f32>(std::clamp(dot(pD - pa, chord) / len2, 0.0, 1.0));
                                    const Vec2f uvP = uvFn(s);
                                    SurfSample samp = evalQuadSurf(uvP.x, uvP.y);
                                    samp.pos = pExact;
                                    a.push_back(addLocalVert(samp, evalQuadUv(uvP.x, uvP.y), sideBit));
                                    t.push_back(s);
                                }
                            }
                        } else {
                            const auto& origR = refs[0];
                            const u32 sub = edgeSub(origR.edge);
                            for (u32 k = 1u; k < sub; ++k) {
                                const f32 s = static_cast<f32>(k) / static_cast<f32>(sub);
                                const Vec2f uvP = uvFn(s);
                                SurfSample samp = evalQuadSurf(uvP.x, uvP.y);
                                samp.pos = evalCanonicalEdgePos(origR, k, sub);
                                a.push_back(addLocalVert(samp, evalQuadUv(uvP.x, uvP.y), sideBit));
                                t.push_back(s);
                            }
                        }
                        a.push_back(ca[c1]);
                        t.push_back(1.0f);
                        return std::pair{std::move(a), std::move(t)};
                    };
                    auto [s0A, s0T] = buildChain(0, 0, 1, 1u << 0, [](f32 s) { return Vec2f{s, 0.0f}; });
                    auto [s1A, s1T] = buildChain(1, 1, 2, 1u << 1, [](f32 s) { return Vec2f{1.0f, s}; });
                    auto [s2A, s2T] = buildChain(2, 2, 3, 1u << 2, [](f32 s) { return Vec2f{1.0f - s, 1.0f}; });
                    auto [s3A, s3T] = buildChain(3, 3, 0, 1u << 3, [](f32 s) { return Vec2f{0.0f, 1.0f - s}; });

                    const u32 effNu = std::clamp<u32>(static_cast<u32>(std::max(s0A.size() - 1, s2A.size() - 1)), 2u, kFastPatchMaxSubdiv);
                    const u32 effNv = std::clamp<u32>(static_cast<u32>(std::max(s1A.size() - 1, s3A.size() - 1)), 2u, kFastPatchMaxSubdiv);
                    const u32 iw = effNu - 1u, ih = effNv - 1u;
                    std::vector<u32> inA(static_cast<size_t>(iw) * ih);
                    for (u32 j = 0; j < ih; ++j) {
                        const f32 v = static_cast<f32>(j + 1u) / static_cast<f32>(effNv);
                        for (u32 i = 0; i < iw; ++i) {
                            const f32 u = static_cast<f32>(i + 1u) / static_cast<f32>(effNu);
                            inA[static_cast<size_t>(j) * iw + i] = addLocalVert(evalQuadSurf(u, v), evalQuadUv(u, v), 0u);
                        }
                    }
                    for (u32 j = 0; j + 1 < ih; ++j) {
                        for (u32 i = 0; i + 1 < iw; ++i) {
                            const u32 a = inA[static_cast<size_t>(j) * iw + i];
                            const u32 b = inA[static_cast<size_t>(j) * iw + i + 1];
                            const u32 c = inA[static_cast<size_t>(j + 1) * iw + i + 1];
                            const u32 d = inA[static_cast<size_t>(j + 1) * iw + i];
                            emitLocalTri(a, b, c);
                            emitLocalTri(a, c, d);
                        }
                    }
                    std::vector<u32> i0A, i1A, i2A, i3A;
                    std::vector<f32> i0T, i1T, i2T, i3T;
                    for (u32 i = 0; i < iw; ++i) { i0A.push_back(inA[i]); i0T.push_back(static_cast<f32>(i + 1u) / static_cast<f32>(effNu)); }
                    for (u32 j = 0; j < ih; ++j) { i1A.push_back(inA[j * iw + (iw - 1)]); i1T.push_back(static_cast<f32>(j + 1u) / static_cast<f32>(effNv)); }
                    for (u32 i = 0; i < iw; ++i) { i2A.push_back(inA[(ih - 1) * iw + (iw - 1 - i)]); i2T.push_back(static_cast<f32>(i + 1u) / static_cast<f32>(effNu)); }
                    for (u32 j = 0; j < ih; ++j) { i3A.push_back(inA[(ih - 1 - j) * iw]); i3T.push_back(static_cast<f32>(j + 1u) / static_cast<f32>(effNv)); }
                    stitchLocal(s0A, s0T, i0A, i0T);
                    stitchLocal(s1A, s1T, i1A, i1T);
                    stitchLocal(s2A, s2T, i2A, i2T);
                    stitchLocal(s3A, s3T, i3A, i3T);
                    continue;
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
            // Flat cap (>5 sides OR planar cell with holes): triangulate all loops via cad::triangulatePolygons2D
            // and emit exact boundary edge flags (zero ear-clipping diagonals!)
            std::vector<std::vector<Vec3d>> loopPos3D;
            loopPos3D.reserve(cell.loops.size());
            for (const auto& lp : cell.loops) {
                std::vector<Vec3d> rp;
                for (const auto& r : lp) {
                    const u32 es = edgeSub(r.edge);
                    for (u32 k = 0; k < es; ++k) {
                        const Vec3f p = evalCanonicalEdgePos(r, k, es);
                        rp.push_back({p.x, p.y, p.z});
                    }
                }
                if (rp.size() >= 3) loopPos3D.push_back(std::move(rp));
            }
            if (loopPos3D.empty()) continue;

            const auto& outer = loopPos3D[0];
            Vec3d newell{0.0, 0.0, 0.0};
            for (size_t i = 0; i < outer.size(); ++i) {
                const Vec3d& a = outer[i];
                const Vec3d& b = outer[(i + 1) % outer.size()];
                newell.x += (a.y - b.y) * (a.z + b.z);
                newell.y += (a.z - b.z) * (a.x + b.x);
                newell.z += (a.x - b.x) * (a.y + b.y);
            }
            const f64 nLen = length(newell);
            if (nLen <= 1e-18) continue;
            const Vec3d nD = newell * (1.0 / nLen);
            const Vec3d axU = normalize(std::abs(nD.x) < 0.8 ? cross(nD, {1.0, 0.0, 0.0}) : cross(nD, {0.0, 1.0, 0.0}));
            const Vec3d axV = cross(nD, axU);
            const Vec3d orig = outer[0];

            std::vector<std::vector<Vec2d>> loops2D;
            std::vector<Vec3f> flatPos3F;
            f64 minU = 1e30, maxU = -1e30, minV = 1e30, maxV = -1e30;
            for (const auto& rp : loopPos3D) {
                std::vector<Vec2d> l2;
                l2.reserve(rp.size());
                for (const Vec3d& p : rp) {
                    const Vec3d d = p - orig;
                    const f64 u = dot(d, axU);
                    const f64 v = dot(d, axV);
                    minU = std::min(minU, u); maxU = std::max(maxU, u);
                    minV = std::min(minV, v); maxV = std::max(maxV, v);
                    l2.push_back({u, v});
                    flatPos3F.push_back(p.toFloat());
                }
                loops2D.push_back(std::move(l2));
            }

            std::vector<Vec2d> triVerts2D;
            std::vector<u32>   capTris;
            std::vector<u8>    capEdges;
            std::vector<u32>   vertOrigIdx;
            if (!cad::triangulatePolygons2D(loops2D, triVerts2D, capTris, &capEdges, &vertOrigIdx)) continue;

            const Vec3f outN = flip ? (-nD).toFloat() : nD.toFloat();
            const f64 span = std::max({maxU - minU, maxV - minV, 1e-6});
            std::vector<u32> capVerts(triVerts2D.size());
            for (size_t i = 0; i < triVerts2D.size(); ++i) {
                const u32 srcI = (i < vertOrigIdx.size() && vertOrigIdx[i] < flatPos3F.size()) ? vertOrigIdx[i] : 0u;
                const Vec2f uv{
                    static_cast<f32>((triVerts2D[i].x - minU) / span),
                    static_cast<f32>((triVerts2D[i].y - minV) / span)
                };
                capVerts[i] = pushVertex({flatPos3F[srcI], outN}, uv, true);
            }
            for (size_t t = 0; t + 2 < capTris.size(); t += 3) {
                const u8 ef = (t / 3 < capEdges.size()) ? capEdges[t / 3] : 0u;
                emitTri(capVerts[capTris[t]], capVerts[capTris[t + 1]], capVerts[capTris[t + 2]], flip, ef);
            }
        }
    }

    if (outMesh.indices.empty()) {
        if (outError) *outError = "SplinePatch produced zero triangles";
        return false;
    }
    outMesh.hasAuthoredUv = (options.patchUV != nullptr);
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
