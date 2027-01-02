#pragma once

// Shared Frame FastPatch CAD & Organic Spline Surface Pure Math (Phase 4).
// Compiles identically via Slang -> DXIL (SM 6.6 native DX12) and Slang -> WGSL (WebGPU).
// Formulas match index.html frame-fast-patch-wgsl 1:1.

static const float FP_PI = 3.14159265359f;

struct FpCubic {
    float3 p0;
    float3 p1;
    float3 p2;
    float3 p3;
};

struct FpRevolution {
    bool   ok;
    float4 hdr;
    float4 axis;
};

struct FpTriCorner {
    uint  k;
    uint  left;
    uint  right;
    float strength;
};

struct FpOrgEdgeCD {
    float3 d0;
    float3 d1;
};

struct FpOrgQuadCore {
    float3 pos;
    float3 du;
    float3 dv;
};

inline float3 fpSafeUnit(float3 v) {
    float l = length(v);
    return l > 1e-12f ? (v / l) : float3(0.0f, 0.0f, 0.0f);
}

inline float3 fpSafeNorm(float3 v) {
    float l = length(v);
    return l > 1e-12f ? (v / l) : float3(0.0f, 1.0f, 0.0f);
}

inline float3 fpPerpVec(float3 v) {
    float3 ax = abs(v.x) < 0.8f ? float3(1.0f, 0.0f, 0.0f) : float3(0.0f, 1.0f, 0.0f);
    return fpSafeNorm(cross(v, ax));
}

inline float3 fpPerpVec(float3 v, float3 axis) {
    return v - axis * dot(v, axis);
}

inline float fpS5(float t) {
    float c = clamp(t, 0.0f, 1.0f);
    return c * c * c * (c * (c * 6.0f - 15.0f) + 10.0f);
}

inline float3 fpBezEval(float3 p0, float3 p1, float3 p2, float3 p3, float t) {
    if (t <= 0.0f) return p0;
    if (t >= 1.0f) return p3;
    float s = 1.0f - t;
    return p0 + (p1 - p0) * (3.0f * s * s * t) + (p2 - p0) * (3.0f * s * t * t) + (p3 - p0) * (t * t * t);
}

inline float3 fpBezDeriv(float3 p0, float3 p1, float3 p2, float3 p3, float t) {
    float s = 1.0f - t;
    return (p1 - p0) * (3.0f * s * s) + (p2 - p1) * (6.0f * s * t) + (p3 - p2) * (3.0f * t * t);
}

inline float3 fpBezTangent(float3 p0, float3 p1, float3 p2, float3 p3, float t) {
    float3 d = fpBezDeriv(p0, p1, p2, p3, t);
    float ch = max(1e-12f, length(p3 - p0));
    if (length(d) > 1e-6f * ch) return fpSafeUnit(d);
    if (t <= 0.5f) {
        float3 d1 = p2 - p0;
        if (length(d1) > 1e-6f * ch) return fpSafeUnit(d1);
        return fpSafeUnit(p3 - p0);
    }
    float3 d2 = p3 - p1;
    if (length(d2) > 1e-6f * ch) return fpSafeUnit(d2);
    return fpSafeUnit(p3 - p0);
}

inline float3 fpHermiteEval(float3 A, float3 B, float3 dA, float3 dB, float s) {
    if (s <= 0.0f) return A;
    if (s >= 1.0f) return B;
    float s2 = s * s;
    float s3 = s2 * s;
    return A + (B - A) * (3.0f * s2 - 2.0f * s3)
         + dA * (s3 - 2.0f * s2 + s)
         + dB * (s3 - s2);
}

inline float fpIdealSpeed(float3 chord, float3 dir) {
    float L = length(chord);
    if (L < 1e-12f) return 0.0f;
    float dp = clamp(dot(dir, chord) / L, 0.0f, 1.0f);
    return (2.0f * L) / (1.0f + dp);
}

inline float3 fpSlerpDir(float3 aIn, float3 bIn, float t) {
    float3 a = fpSafeUnit(aIn);
    float3 b = fpSafeUnit(bIn);
    float la = length(a);
    float lb = length(b);
    if (la < 0.5f && lb < 0.5f) return float3(0.0f, 1.0f, 0.0f);
    if (la < 0.5f) return b;
    if (lb < 0.5f) return a;
    float dp = clamp(dot(a, b), -1.0f, 1.0f);
    if (dp > 0.9999f) return fpSafeNorm(lerp(a, b, t));
    if (dp < -0.9999f) {
        float3 p = fpPerpVec(a);
        float ang = t * 3.14159265f;
        return a * cos(ang) + p * sin(ang);
    }
    float theta = acos(dp);
    float invSin = 1.0f / max(sin(theta), 1e-6f);
    return fpSafeNorm(a * (sin((1.0f - t) * theta) * invSin) + b * (sin(t * theta) * invSin));
}

inline float fpAngularBlend(float3 dA, float3 dB, float t) {
    float3 a = fpSafeUnit(dA);
    float3 b = fpSafeUnit(dB);
    float dp = clamp(dot(a, b), -1.0f, 1.0f);
    if (dp > 0.9999f) return t;
    float theta = acos(dp);
    float wA = sin((1.0f - t) * theta);
    float wB = sin(t * theta);
    return wB / max(wA + wB, 1e-12f);
}

inline float3 fpSlerpDir(float3 a, float3 b, float t, float3 fallbackMid) {
    float dp = clamp(dot(a, b), -1.0f, 1.0f);
    if (dp > 0.99999f) return fpSafeUnit(lerp(a, b, t));
    if (dp < -0.99999f) {
        float3 mid = fpPerpVec(fallbackMid, a);
        if (length(mid) < 1e-6f) {
            float3 ax = (abs(a.x) < 0.8f) ? float3(1.0f, 0.0f, 0.0f) : float3(0.0f, 1.0f, 0.0f);
            mid = fpPerpVec(ax, a);
        }
        mid = fpSafeUnit(mid);
        float ang = FP_PI * t;
        return fpSafeUnit(a * cos(ang) + mid * sin(ang));
    }
    float ang  = acos(dp);
    float invS = 1.0f / max(1e-12f, sin(ang));
    return fpSafeUnit(a * (sin((1.0f - t) * ang) * invS) + b * (sin(t * ang) * invS));
}

inline float3 fpAngularBlendDir(float3 a, float3 b, float w) {
    return fpSlerpDir(a, b, w, a + b);
}

inline bool fpIsCanonicalEdge(float3 p0, float3 p3) {
    if (p0.x != p3.x) return p0.x < p3.x;
    if (p0.y != p3.y) return p0.y < p3.y;
    return p0.z <= p3.z;
}

inline float4 fpLineWeights(FpCubic c) {
    float3 d = c.p3 - c.p0;
    float l2 = dot(d, d);
    if (l2 <= 1e-20f) return float4(-1.0f, -1.0f, -1.0f, -1.0f);
    float w1 = dot(c.p1 - c.p0, d) / l2;
    float w2 = dot(c.p2 - c.p0, d) / l2;
    if (w1 < -1e-5f || w2 > 1.0f + 1e-5f || w2 < w1 - 1e-5f) return float4(-1.0f, -1.0f, -1.0f, -1.0f);
    float tol = 1e-4f * sqrt(l2);
    if (length((c.p1 - c.p0) - d * w1) > tol || length((c.p2 - c.p0) - d * w2) > tol) return float4(-1.0f, -1.0f, -1.0f, -1.0f);
    return float4(1.0f, w1, w2, 0.0f);
}

inline float3 fpAimInPlane(float3 cVec, float3 T, float3 R) {
    float cT = dot(cVec, T);
    float cR = dot(cVec, R);
    float m  = sqrt(cT * cT + cR * cR);
    return (m > 1e-6f) ? (T * (cT / m) + R * (cR / m)) : R;
}

inline float3 fpLagrange5(float3 p0, float3 p1, float3 p2, float3 p3, float3 p4, float t) {
    float u = clamp(t, 0.0f, 1.0f) * 4.0f;
    float u1 = u - 1.0f;
    float u2 = u - 2.0f;
    float u3 = u - 3.0f;
    float u4 = u - 4.0f;
    float L1 = (u * u2 * u3 * u4) * (-1.0f / 6.0f);
    float L2 = (u * u1 * u3 * u4) * 0.25f;
    float L3 = (u * u1 * u2 * u4) * (-1.0f / 6.0f);
    float L4 = (u * u1 * u2 * u3) * (1.0f / 24.0f);
    return p0 + (p1 - p0) * L1 + (p2 - p0) * L2 + (p3 - p0) * L3 + (p4 - p0) * L4;
}

inline float3 fpCubicPt(FpCubic c, uint j) {
    return (j == 0u) ? c.p0 : ((j == 1u) ? c.p1 : ((j == 2u) ? c.p2 : c.p3));
}

// A pair of circular rails and rotated copies of all four profile controls
// define a tensor product, including after conversion to an editable cage.
inline FpRevolution fpDetectRevolution(float signFlip, uint side, FpCubic a, FpCubic arc, FpCubic b, FpCubic back) {
    FpRevolution res;
    res.ok   = false;
    res.hdr  = float4(0.0f, 0.0f, 0.0f, 0.0f);
    res.axis = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float3 chord = arc.p3 - arc.p0;
    float3 h     = arc.p1 - arc.p0;
    float3 g     = arc.p3 - arc.p2;
    float  d2    = dot(chord, chord);
    float3 cr    = cross(h, g);
    float  area  = length(cr);
    if (d2 < 1e-20f || area < 1e-5f * d2) return res;
    float3 axis  = cr / area;
    float  w     = dot(h, chord) / d2;
    float  m     = -dot(h, cross(axis, chord)) / d2;
    float  eps   = 2e-5f * max(length(a.p3 - a.p0), sqrt(d2));
    if (w <= 0.0f || m <= 0.0f || abs(dot(axis, chord)) > eps ||
        length(g - (w * chord + m * cross(axis, chord))) > eps) return res;
    float3 other = back.p0 - back.p3;
    float3 skew  = m * cross(axis, other);
    if (length((back.p2 - back.p3) - (w * other - skew)) > eps ||
        length((back.p0 - back.p1) - (w * other + skew)) > eps) return res;
    float  hh    = dot(h, h);
    float  cosA  = dot(h, g) / hh;
    float  sinA  = area / hh;
    if (abs(3.0f * length(h) / sqrt(d2) * (1.0f + sqrt(max(0.0f, 0.5f + 0.5f * cosA))) - 2.0f) > 0.001f) return res;
    for (uint j = 0u; j < 3u; ++j) {
        float3 d = fpCubicPt(a, j) - a.p3;
        float3 rotated = d * cosA + cross(axis, d) * sinA + axis * dot(axis, d) * (1.0f - cosA);
        if (length((fpCubicPt(b, 3u - j) - b.p0) - rotated) > eps) return res;
    }
    res.ok   = true;
    res.hdr  = float4(signFlip, 3.0f + float(side), w, m);
    res.axis = float4(axis, 0.0f);
    return res;
}

inline float3 fpEvalRevolutionSpan(float3 a, float3 b, float3 axis, float w, float m, float tBez) {
    float3 d = b - a;
    float3 skew = m * cross(axis, d);
    return fpBezEval(a, a + w * d - skew, b - w * d - skew, b, tBez);
}

inline float3 fpEvalCoonsQuad(float3 c00, float3 c10, float3 c01, float3 c11,
                              float3 bottom, float3 top, float3 left, float3 right,
                              float u, float v) {
    return lerp(bottom, top, v) + (lerp(left, right, u) - lerp(lerp(c00, c10, u), lerp(c01, c11, u), v));
}

// Triangular grid corner concentration detector, symmetric 3-sided blend, and corner rail grading.
inline FpTriCorner fpGridTriCorner(float3 midFrac) {
    float3 mid = midFrac - float3(0.5f, 0.5f, 0.5f);
    float3 score = -mid * mid.zxy;
    uint k = (score.y > score.x) ? 1u : 0u;
    float sk = (k == 0u) ? score.x : score.y;
    if (score.z > sk) { k = 2u; sk = score.z; }
    uint left  = (k + 1u) % 3u;
    uint right = (k + 2u) % 3u;
    float sL = (left == 0u) ? score.x : ((left == 1u) ? score.y : score.z);
    float sR = (right == 0u) ? score.x : ((right == 1u) ? score.y : score.z);
    FpTriCorner res;
    res.k        = k;
    res.left     = left;
    res.right    = right;
    res.strength = smoothstep(0.0001f, 0.004f, sk - max(0.0f, max(sL, sR)));
    return res;
}

inline float3 fpGridTriSymQ(float3 b) {
    float3 span = b + b.yzx;
    return b.yzx / max(span, float3(1e-8f, 1e-8f, 1e-8f));
}

inline float3 fpGridTriSymBlend(float3 b, float3 q, float3 f) {
    float3 weights = b * b.yzx;
    float3 span = b + b.yzx;
    float3 shift = (f - q) * span * weights / max(dot(weights, float3(1.0f, 1.0f, 1.0f)), 1e-8f);
    return b + (shift.zxy - shift);
}

inline float3 fpGridTriRailRow(uint k, float q, float fK, float fRight, float3 first, float3 last) {
    float h = lerp(fK, 1.0f - fRight, q);
    float scale = max(0.65f, length(lerp(first, last, q)));
    float falloff = (1.0f - h) * (1.0f - h);
    h += h * (1.0f / scale - 1.0f) * falloff * falloff;
    float a = 1.0f - h;
    float b = h * (1.0f - q);
    float c = h * q;
    if (k == 0u) return float3(a, b, c);
    if (k == 1u) return float3(c, a, b);
    return float3(b, c, a);
}

// Sparse-corner quad grading & inverse arcToBez knot blending.
inline uint2 fpSparseQuadRails(uint flags, uint4 cellEdges) {
    bool revX = (flags & 8u) != 0u;
    bool revY = (flags & 16u) != 0u;
    uint railX = revY ? cellEdges.x : (cellEdges.z ^ 1u);
    uint railY = revX ? (cellEdges.w ^ 1u) : cellEdges.y;
    return uint2(railX, railY);
}

inline float2 fpGradeSparseQuad(uint flags, float2 uv, float2 knots) {
    bool revX = (flags & 8u) != 0u;
    bool revY = (flags & 16u) != 0u;
    float2 q = float2(revX ? (1.0f - uv.x) : uv.x, revY ? (1.0f - uv.y) : uv.y);
    float2 railUV = float2(revX ? (1.0f - knots.x) : knots.x, revY ? (1.0f - knots.y) : knots.y);
    float2 t = q.yx * q.yx;
    float2 ramp = lerp(q - 0.5f * q * q, float2(1.0f, 1.0f), t * t);
    float2 w = float2((railUV.x > q.x) ? ramp.x : 1.0f, (railUV.y > q.y) ? ramp.y : 1.0f);
    return lerp(uv, knots, w);
}

inline float fpEdgeKnotBlend(float a, float b, float z, uint j) {
    return lerp(a, b, z - float(j));
}

inline float fpRmfArcFromTable(float w0, float w1, float frac, bool rev, bool flipped) {
    float f = lerp(w0, w1, frac);
    return (rev != flipped) ? (1.0f - f) : f;
}

// --- Organic 16-Entry Cumulative Length+Turn Density Table Inversion (matches orgBezierT) ---
inline float fpDensityAt(float4 d0, float4 d1, float4 d2, float4 d3, uint idx) {
    uint grp = idx >> 2u;
    uint c   = idx & 3u;
    float4 v = (grp == 0u) ? d0 : ((grp == 1u) ? d1 : ((grp == 2u) ? d2 : d3));
    return (c == 0u) ? v.x : ((c == 1u) ? v.y : ((c == 2u) ? v.z : v.w));
}

inline float fpSampleOrgDensity(float4 d0, float4 d1, float4 d2, float4 d3, float fraction, bool reversed) {
    if (fraction <= 0.0f || fraction >= 1.0f) return clamp(fraction, 0.0f, 1.0f);
    if (d0.x == 0.0f) return fraction;
    float s = reversed ? (1.0f - fraction) : fraction;
    uint lo = 0u;
    uint hi = 16u;
    float a = 0.0f;
    float b = 1.0f;
    for (uint j = 0u; j < 4u; ++j) {
        uint m = (lo + hi) >> 1u;
        float q = fpDensityAt(d0, d1, d2, d3, m - 1u);
        if (q <= s) {
            lo = m;
            a = q;
        } else {
            hi = m;
            b = q;
        }
    }
    float t = (float(lo) + (s - a) / max(1e-12f, b - a)) * (1.0f / 16.0f);
    return reversed ? (1.0f - t) : t;
}

// --- Organic Gregory Cross-Derivatives, Normal-Rotation Row Bias & Patch Evaluators ---
inline FpCubic fpOrgShiftEdge(FpCubic c, float3 refP) {
    FpCubic r;
    r.p0 = c.p0 - refP;
    r.p1 = c.p1 - refP;
    r.p2 = c.p2 - refP;
    r.p3 = c.p3 - refP;
    return r;
}

inline float3 fpOrgLoadB0(FpCubic cPrev, FpCubic cCur) {
    float3 p0 = cCur.p0;
    float3 raw = cPrev.p2 - p0;
    float3 ch = cPrev.p0 - p0;
    return length(raw) > 1e-6f * max(1e-12f, length(ch)) ? raw : (ch * (1.0f / 3.0f));
}

inline float3 fpOrgLoadB3(FpCubic cCur, FpCubic cNext) {
    float3 p3 = cCur.p3;
    float3 raw = cNext.p1 - p3;
    float3 ch = cNext.p3 - p3;
    return length(raw) > 1e-6f * max(1e-12f, length(ch)) ? raw : (ch * (1.0f / 3.0f));
}

inline FpOrgEdgeCD fpOrgEdgeCDQuad(FpCubic cPrev, FpCubic cCur, FpCubic cNext, FpCubic cOpp) {
    float3 p0 = cCur.p0;
    float3 p1 = cCur.p1;
    float3 p2 = cCur.p2;
    float3 p3 = cCur.p3;
    float ch = max(1e-12f, length(p3 - p0));
    float3 a0 = p1 - p0;
    float3 a1 = p2 - p1;
    float3 a3 = p3 - p2;
    float3 t0Fallback = length(p2 - p0) > 1e-6f * ch ? (p2 - p0) : (p3 - p0);
    float3 t3Fallback = length(p3 - p1) > 1e-6f * ch ? (p3 - p1) : (p3 - p0);
    float3 T0 = fpSafeUnit(length(a0) > 1e-6f * ch ? a0 : t0Fallback);
    float3 T3 = fpSafeUnit(length(a3) > 1e-6f * ch ? a3 : t3Fallback);

    float3 b0 = fpOrgLoadB0(cPrev, cCur);
    float3 b3 = fpOrgLoadB3(cCur, cNext);

    float3 g0Raw = b0 - T0 * dot(b0, T0);
    float h0 = length(g0Raw);
    float3 g0 = h0 > 1e-7f * max(1.0f, ch) ? (g0Raw / max(h0, 1e-20f)) : float3(0.0f, 0.0f, 0.0f);
    float3 g3Raw = b3 - T3 * dot(b3, T3);
    float h3 = length(g3Raw);
    float3 g3 = h3 > 1e-7f * max(1.0f, ch) ? (g3Raw / max(h3, 1e-20f)) : float3(0.0f, 0.0f, 0.0f);

    float a0Len = length(a0);
    float a3Len = length(a3);
    bool hasA0 = a0Len > 1e-6f * max(1.0f, ch);
    bool hasA3 = a3Len > 1e-6f * max(1.0f, ch);
    float k0 = hasA0 ? (dot(b0, T0) / max(a0Len, 1e-20f)) : 0.0f;
    float k3 = hasA3 ? (dot(b3, T3) / max(a3Len, 1e-20f)) : 0.0f;
    float3 res0 = hasA0 ? float3(0.0f, 0.0f, 0.0f) : (T0 * dot(b0, T0));
    float3 res3 = hasA3 ? float3(0.0f, 0.0f, 0.0f) : (T3 * dot(b3, T3));

    float hLin = 0.5f * (h0 + h3);
    float hm = hLin;
    if (h0 > 1e-7f * max(1.0f, ch) && h3 > 1e-7f * max(1.0f, ch)) {
        float3 ch0 = cOpp.p3 - p0;
        float3 ch1 = cOpp.p0 - p3;
        float3 chM = fpBezEval(cOpp.p0, cOpp.p1, cOpp.p2, cOpp.p3, 0.5f) - fpBezEval(p0, p1, p2, p3, 0.5f);
        float3 gMid = fpSafeUnit(g0 + g3);
        if (length(gMid) > 0.5f) {
            float id0 = fpIdealSpeed(ch0, fpSafeUnit(b0)) * (1.0f / 3.0f);
            float id1 = fpIdealSpeed(ch1, fpSafeUnit(b3)) * (1.0f / 3.0f);
            float idM = fpIdealSpeed(chM, gMid) * (1.0f / 3.0f);
            float tau0 = id0 > 1e-6f ? clamp(length(b0) / max(id0, 1e-12f), 0.1f, 2.5f) : 1.0f;
            float tau1 = id1 > 1e-6f ? clamp(length(b3) / max(id1, 1e-12f), 0.1f, 2.5f) : 1.0f;
            float hTarget = 0.5f * (tau0 + tau1) * idM;
            hm = clamp(2.0f * hTarget - hLin, 0.25f * hLin, 3.0f * max(h0, h3));
        }
    }

    FpOrgEdgeCD outCd;
    outCd.d0 = (a1 * (2.0f * k0) + a0 * k3 + g0 * (2.0f * hm) + g3 * h0 + res0 * 2.0f + res3) * (1.0f / 3.0f);
    outCd.d1 = (a3 * k0 + a1 * (2.0f * k3) + g0 * h3 + g3 * (2.0f * hm) + res0 + res3 * 2.0f) * (1.0f / 3.0f);
    return outCd;
}

inline FpOrgEdgeCD fpOrgEdgeCD(FpCubic cPrev, FpCubic cCur, FpCubic cNext) {
    float3 p0 = cCur.p0;
    float3 p1 = cCur.p1;
    float3 p2 = cCur.p2;
    float3 p3 = cCur.p3;
    float ch = max(1e-12f, length(p3 - p0));
    float3 a0 = p1 - p0;
    float3 a1 = p2 - p1;
    float3 a3 = p3 - p2;
    float3 t0Fallback = length(p2 - p0) > 1e-6f * ch ? (p2 - p0) : (p3 - p0);
    float3 t3Fallback = length(p3 - p1) > 1e-6f * ch ? (p3 - p1) : (p3 - p0);
    float3 T0 = fpSafeUnit(length(a0) > 1e-6f * ch ? a0 : t0Fallback);
    float3 T3 = fpSafeUnit(length(a3) > 1e-6f * ch ? a3 : t3Fallback);

    float3 b0 = fpOrgLoadB0(cPrev, cCur);
    float3 b3 = fpOrgLoadB3(cCur, cNext);

    float3 g0Raw = b0 - T0 * dot(b0, T0);
    float h0 = length(g0Raw);
    float3 g0 = h0 > 1e-7f * max(1.0f, ch) ? (g0Raw / max(h0, 1e-20f)) : float3(0.0f, 0.0f, 0.0f);
    float3 g3Raw = b3 - T3 * dot(b3, T3);
    float h3 = length(g3Raw);
    float3 g3 = h3 > 1e-7f * max(1.0f, ch) ? (g3Raw / max(h3, 1e-20f)) : float3(0.0f, 0.0f, 0.0f);

    float a0Len = length(a0);
    float a3Len = length(a3);
    bool hasA0 = a0Len > 1e-6f * max(1.0f, ch);
    bool hasA3 = a3Len > 1e-6f * max(1.0f, ch);
    float k0 = hasA0 ? (dot(b0, T0) / max(a0Len, 1e-20f)) : 0.0f;
    float k3 = hasA3 ? (dot(b3, T3) / max(a3Len, 1e-20f)) : 0.0f;
    float3 res0 = hasA0 ? float3(0.0f, 0.0f, 0.0f) : (T0 * dot(b0, T0));
    float3 res3 = hasA3 ? float3(0.0f, 0.0f, 0.0f) : (T3 * dot(b3, T3));

    FpOrgEdgeCD outCd;
    outCd.d0 = (a1 * (2.0f * k0) + a0 * k3 + g0 * h0 + g3 * h0 + g0 * h3 + res0 * 2.0f + res3) * (1.0f / 3.0f);
    outCd.d1 = (a3 * k0 + a1 * (2.0f * k3) + g3 * h0 + g0 * h3 + g3 * h3 + res0 + res3 * 2.0f) * (1.0f / 3.0f);
    return outCd;
}

inline float3 fpOrgSectionNormal(FpCubic a, FpCubic b, float t) {
    float3 tangent = fpBezDeriv(a.p0, a.p1, a.p2, a.p3, t) + fpBezDeriv(b.p3, b.p2, b.p1, b.p0, t);
    float3 span = fpBezEval(b.p3, b.p2, b.p1, b.p0, t) - fpBezEval(a.p0, a.p1, a.p2, a.p3, t);
    return fpSafeNorm(cross(tangent, span));
}

inline float fpOrgSurfaceShift(FpCubic a, FpCubic b, float t) {
    float3 n0 = fpOrgSectionNormal(a, b, 0.0f);
    float3 n1 = fpOrgSectionNormal(a, b, 0.25f);
    float3 n2 = fpOrgSectionNormal(a, b, 0.5f);
    float3 n3 = fpOrgSectionNormal(a, b, 0.75f);
    float3 n4 = fpOrgSectionNormal(a, b, 1.0f);
    float4 turns = float4(length(n0 - n1), length(n1 - n2), length(n2 - n3), length(n3 - n4));
    float sum = dot(turns, float4(1.0f, 1.0f, 1.0f, 1.0f));
    float bias = dot(turns, float4(-1.0f, -0.5f, 0.5f, 1.0f));
    float ends = dot(turns, float4(1.0f, -1.0f, -1.0f, 1.0f));
    return t * (1.0f - t) * (bias + ends * (2.0f * t - 1.0f)) / (0.5f + sum);
}

inline float3 fpEvalOrgTriPosRaw(FpCubic c0, FpCubic c1, FpCubic c2,
                                 FpOrgEdgeCD cd0, FpOrgEdgeCD cd1, FpOrgEdgeCD cd2,
                                 float w1, float w2) {
    float w0 = max(0.0f, 1.0f - w1 - w2);
    float3 p300 = c0.p0; float3 p210 = c0.p1; float3 p120 = c0.p2;
    float3 p030 = c1.p0; float3 p021 = c1.p1; float3 p012 = c1.p2;
    float3 p003 = c2.p0; float3 p102 = c2.p1; float3 p201 = c2.p2;

    float3 c0a = ((p210 + cd0.d0) * 3.0f - p201) * 0.5f;
    float3 c0b = ((p120 + cd0.d1) * 3.0f - p021) * 0.5f;
    float3 c1a = ((p021 + cd1.d0) * 3.0f - p120) * 0.5f;
    float3 c1b = ((p012 + cd1.d1) * 3.0f - p102) * 0.5f;
    float3 c2a = ((p102 + cd2.d0) * 3.0f - p012) * 0.5f;
    float3 c2b = ((p201 + cd2.d1) * 3.0f - p210) * 0.5f;

    float3 C0 = (c0a * w0 + c0b * w1) / max(w0 + w1, 1e-12f);
    float3 C1 = (c1a * w1 + c1b * w2) / max(w1 + w2, 1e-12f);
    float3 C2 = (c2a * w2 + c2b * w0) / max(w2 + w0, 1e-12f);
    float W0 = (w0 * w1) * (w0 * w1);
    float W1 = (w1 * w2) * (w1 * w2);
    float W2 = (w2 * w0) * (w2 * w0);
    float Wsum = W0 + W1 + W2;
    float3 C = (Wsum > 1e-24f)
        ? ((C0 * W0 + C1 * W1 + C2 * W2) / max(Wsum, 1e-24f))
        : ((c0a + c0b + c1a + c1b + c2a + c2b) * (1.0f / 6.0f));

    float w02 = w0 * w0;
    float w12 = w1 * w1;
    float w22 = w2 * w2;
    return p300 * (w02 * w0) + p030 * (w12 * w1) + p003 * (w22 * w2)
         + (p210 * (w02 * w1) + p120 * (w0 * w12) + p021 * (w12 * w2)
          + p012 * (w1 * w22) + p102 * (w22 * w0) + p201 * (w2 * w02)) * 3.0f
         + C * (6.0f * w0 * w1 * w2);
}

inline FpOrgQuadCore fpEvalOrgQuadCore(FpCubic c0, FpCubic c1, FpCubic c2, FpCubic c3, float uIn, float vIn) {
    FpOrgEdgeCD cd0 = fpOrgEdgeCDQuad(c3, c0, c1, c2);
    FpOrgEdgeCD cd1 = fpOrgEdgeCDQuad(c0, c1, c2, c3);
    FpOrgEdgeCD cd2 = fpOrgEdgeCDQuad(c1, c2, c3, c0);
    FpOrgEdgeCD cd3 = fpOrgEdgeCDQuad(c2, c3, c0, c1);

    float3 p00 = c0.p0; float3 p10 = c0.p1; float3 p20 = c0.p2;
    float3 p30 = c1.p0; float3 p31 = c1.p1; float3 p32 = c1.p2;
    float3 p33 = c2.p0; float3 p23 = c2.p1; float3 p13 = c2.p2;
    float3 p03 = c3.p0; float3 p02 = c3.p1; float3 p01 = c3.p2;

    float3 d10 = cd0.d0; float3 d20 = cd0.d1;
    float3 d11 = cd1.d0; float3 d21 = cd1.d1;
    float3 d12 = cd2.d0; float3 d22 = cd2.d1;
    float3 d13 = cd3.d0; float3 d23 = cd3.d1;

    float3 f11v = p10 + d10; float3 f21v = p20 + d20;
    float3 f21u = p31 + d11; float3 f22u = p32 + d21;
    float3 f22v = p23 + d12; float3 f12v = p13 + d22;
    float3 f12u = p02 + d13; float3 f11u = p01 + d23;

    float u = clamp(uIn, 0.0f, 1.0f);
    float v = clamp(vIn, 0.0f, 1.0f);
    if (min(min(u, 1.0f - u), min(v, 1.0f - v)) > 1e-6f) {
        float shiftU = 1.5f * v * (1.0f - v) * fpOrgSurfaceShift(c0, c2, u);
        float shiftV = 1.5f * u * (1.0f - u) * fpOrgSurfaceShift(c1, c3, v);
        u += shiftU;
        v += shiftV;
    }
    float um = 1.0f - u;
    float vm = 1.0f - v;
    float bu0 = um * um * um; float bu1 = 3.0f * um * um * u; float bu2 = 3.0f * um * u * u; float bu3 = u * u * u;
    float bv0 = vm * vm * vm; float bv1 = 3.0f * vm * vm * v; float bv2 = 3.0f * vm * v * v; float bv3 = v * v * v;
    float dbu0 = -3.0f * um * um; float dbu1 = 3.0f * um * (1.0f - 3.0f * u); float dbu2 = 3.0f * u * (2.0f - 3.0f * u); float dbu3 = 3.0f * u * u;
    float dbv0 = -3.0f * vm * vm; float dbv1 = 3.0f * vm * (1.0f - 3.0f * v); float dbv2 = 3.0f * v * (2.0f - 3.0f * v); float dbv3 = 3.0f * v * v;

    float s00 = max(u + v, 1e-12f);
    float s10 = max(um + v, 1e-12f);
    float s11 = max(um + vm, 1e-12f);
    float s01 = max(u + vm, 1e-12f);

    float3 q11 = (f11v * u + f11u * v) / s00;
    float3 q21 = (f21v * um + f21u * v) / s10;
    float3 q22 = (f22v * um + f22u * vm) / s11;
    float3 q12 = (f12v * u + f12u * vm) / s01;

    float3 row0 = p00 * bu0 + p10 * bu1 + p20 * bu2 + p30 * bu3;
    float3 row1 = p01 * bu0 + q11 * bu1 + q21 * bu2 + p31 * bu3;
    float3 row2 = p02 * bu0 + q12 * bu1 + q22 * bu2 + p32 * bu3;
    float3 row3 = p03 * bu0 + p13 * bu1 + p23 * bu2 + p33 * bu3;

    FpOrgQuadCore res;
    res.pos = row0 * bv0 + row1 * bv1 + row2 * bv2 + row3 * bv3;
    if (v <= 1e-6f) {
        res.du = fpBezTangent(p00, p10, p20, p30, u);
        res.dv = fpBezEval(fpOrgLoadB0(c3, c0), d10, d20, fpOrgLoadB3(c0, c1), u) * 3.0f;
    } else if (v >= 1.0f - 1e-6f) {
        res.du = fpBezTangent(p03, p13, p23, p33, u);
        res.dv = fpBezEval(fpOrgLoadB3(c2, c3), d22, d12, fpOrgLoadB0(c1, c2), u) * -3.0f;
    } else if (u <= 1e-6f) {
        res.dv = fpBezTangent(p00, p01, p02, p03, v);
        res.du = fpBezEval(fpOrgLoadB3(c3, c0), d23, d13, fpOrgLoadB0(c2, c3), v) * 3.0f;
    } else if (u >= 1.0f - 1e-6f) {
        res.dv = fpBezTangent(p30, p31, p32, p33, v);
        res.du = fpBezEval(fpOrgLoadB0(c0, c1), d11, d21, fpOrgLoadB3(c1, c2), v) * -3.0f;
    } else {
        float3 dq11u = (f11v - f11u) * (v / (s00 * s00));
        float3 dq11v = (f11u - f11v) * (u / (s00 * s00));
        float3 dq21u = (f21u - f21v) * (v / (s10 * s10));
        float3 dq21v = (f21u - f21v) * (um / (s10 * s10));
        float3 dq22u = (f22u - f22v) * (vm / (s11 * s11));
        float3 dq22v = (f22v - f22u) * (um / (s11 * s11));
        float3 dq12u = (f12v - f12u) * (vm / (s01 * s01));
        float3 dq12v = (f12v - f12u) * (u / (s01 * s01));

        float3 drow0u = p00 * dbu0 + p10 * dbu1 + p20 * dbu2 + p30 * dbu3;
        float3 drow1u = p01 * dbu0 + q11 * dbu1 + q21 * dbu2 + p31 * dbu3 + dq11u * bu1 + dq21u * bu2;
        float3 drow2u = p02 * dbu0 + q12 * dbu1 + q22 * dbu2 + p32 * dbu3 + dq12u * bu1 + dq22u * bu2;
        float3 drow3u = p03 * dbu0 + p13 * dbu1 + p23 * dbu2 + p33 * dbu3;
        res.du = drow0u * bv0 + drow1u * bv1 + drow2u * bv2 + drow3u * bv3;
        res.dv = row0 * dbv0 + row1 * dbv1 + row2 * dbv2 + row3 * dbv3
               + (dq11v * bu1 + dq21v * bu2) * bv1 + (dq12v * bu1 + dq22v * bu2) * bv2;
    }
    return res;
}
