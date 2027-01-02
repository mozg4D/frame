#pragma once

#include "shared/frame_patch_math.slang"

// Single-source FastPatch CAD (RMF-Ribbon) & Organic (Gregory) evaluation algorithms.
// Pure host-independent core included by:
//   - native/shaders/shared/frame_fast_patch.slang (WebGPU WGSL via tools/sync-slang-wgsl.mjs)
//   - native/shaders/spline_rmf_ribbon.slang       (DX12 SM 6.6 bindless DXIL)
// Zero host-specific bindings or preprocessor conditionals.

static const uint  FP_RMF_N       = 16u;
static const uint  FP_EDGE_STRIDE = 21u;
static const uint  FP_CELL_STRIDE = 36u;

static const float FP_PENT_VX[5]  = { 0.0f, 0.951056516f, 0.587785252f, -0.587785252f, -0.951056516f };
static const float FP_PENT_VY[5]  = { -1.0f, -0.309016994f, 0.809016994f, 0.809016994f, -0.309016994f };
static const float FP_PENT_SCALE  = 1.051462224f;
static const float FP_PENT_ALPHAH = 2.472135955f;

struct FpRMFQuery {
    float3 t;
    float3 r;
    float3 s;
    float  f;
};

struct FpCrossSample {
    float3 d;
    float3 R;
    float3 T;
    float  f;
};

struct FpCrossBuild {
    float4 p0;
    float4 p1;
    float4 p2;
};

struct FpSurfSample {
    float3 pos;
    float3 norm;
};

struct FpOrgQuadRaw {
    float3 pos;
    float3 n;
    float  s;
};

inline FpCubic fpToCubic(float3 cp[4]) {
    FpCubic c = { cp[0], cp[1], cp[2], cp[3] };
    return c;
}

// =============================================================================
// PASS 1: Canonical 16-Step Bishop/RMF Frame & Arc-Length Table Preparation
// =============================================================================

inline void fpCorePrepEdge(StructuredBuffer<float4> cageVerts,
                           StructuredBuffer<float4> cageEdges,
                           RWStructuredBuffer<float4> edgeTables,
                           uint ei) {
    float4 e0 = cageEdges[ei * 2u];
    float4 e1 = cageEdges[ei * 2u + 1u];
    uint aIdx = asuint(e0.w);
    uint bIdx = asuint(e1.w);
    float3 p0 = cageVerts[aIdx].xyz;
    float3 p3 = cageVerts[bIdx].xyz;
    float3 ha = e0.xyz;
    float3 hb = e1.xyz;

    float ch = length(p3 - p0);
    bool straight = (ch > 1e-12f) && (length(ha) <= 1e-6f * ch) && (length(hb) <= 1e-6f * ch);
    float3 p1 = straight ? lerp(p0, p3, 1.0f / 3.0f) : (p0 + ha);
    float3 p2 = straight ? lerp(p0, p3, 2.0f / 3.0f) : (p3 + hb);

    bool flipped = !fpIsCanonicalEdge(p0, p3);
    float3 c0 = flipped ? p3 : p0;
    float3 c1 = flipped ? p2 : p1;
    float3 c2 = flipped ? p1 : p2;
    float3 c3 = flipped ? p0 : p3;

    // Shift control polygon locally by c0 for maximum f32 RMF accuracy.
    float3 q0 = float3(0.0f, 0.0f, 0.0f);
    float3 q1 = c1 - c0;
    float3 q2 = c2 - c0;
    float3 q3 = c3 - c0;

    float3 pts[17];
    float3 T[17];
    float  cum[17];
    cum[0] = 0.0f;
    for (uint i = 0u; i <= FP_RMF_N; ++i) {
        float u = float(i) / float(FP_RMF_N);
        pts[i] = fpBezEval(q0, q1, q2, q3, u);
        T[i]   = fpBezTangent(q0, q1, q2, q3, u);
        if (i > 0u) {
            cum[i] = cum[i - 1u] + length(pts[i] - pts[i - 1u]);
        }
    }
    float totalLen = max(cum[FP_RMF_N], 1e-12f);
    float invTotal = 1.0f / totalLen;

    float3 t0 = T[0];
    float3 rPrev = (abs(t0.x) < 0.8f)
        ? fpSafeUnit(float3(1.0f - t0.x * t0.x, -t0.y * t0.x, -t0.z * t0.x))
        : fpSafeUnit(float3(-t0.x * t0.y, 1.0f - t0.y * t0.y, -t0.z * t0.y));

    uint eb = ei * FP_EDGE_STRIDE;
    edgeTables[eb + 0u] = float4(p0, totalLen);
    edgeTables[eb + 1u] = float4(p1, flipped ? 1.0f : 0.0f);
    edgeTables[eb + 2u] = float4(p2, straight ? 1.0f : 0.0f);
    edgeTables[eb + 3u] = float4(p3, 0.0f);
    edgeTables[eb + 4u] = float4(rPrev, 0.0f);

    for (uint i = 0u; i < FP_RMF_N; ++i) {
        float3 v1 = pts[i + 1u] - pts[i];
        float c1Len2 = dot(v1, v1);
        float3 rL = rPrev;
        float3 tL = T[i];
        if (c1Len2 > 1e-24f) {
            float s1 = 2.0f / c1Len2;
            rL -= v1 * (s1 * dot(v1, rL));
            tL -= v1 * (s1 * dot(v1, tL));
        }
        float3 v2 = T[i + 1u] - tL;
        float c2Len2 = dot(v2, v2);
        float3 rN = rL;
        if (c2Len2 > 1e-24f) {
            rN -= v2 * (2.0f * dot(v2, rL) / c2Len2);
        }
        float3 tn = T[i + 1u];
        rN = fpSafeUnit(rN - tn * dot(rN, tn));
        rPrev = rN;
        edgeTables[eb + 4u + i + 1u] = float4(rN, cum[i + 1u] * invTotal);
    }
}

// =============================================================================
// Shared Edge / RMF / Cross-Field Query Helpers
// =============================================================================

inline void fpCoreLoadEdgePts(StructuredBuffer<float4> edgeTables, uint packed, out float3 cp[4]) {
    uint eb  = (packed >> 1u) * FP_EDGE_STRIDE;
    bool rev = (packed & 1u) != 0u;
    float3 a0 = edgeTables[eb + 0u].xyz;
    float3 a1 = edgeTables[eb + 1u].xyz;
    float3 a2 = edgeTables[eb + 2u].xyz;
    float3 a3 = edgeTables[eb + 3u].xyz;
    cp[0] = rev ? a3 : a0;
    cp[1] = rev ? a2 : a1;
    cp[2] = rev ? a1 : a2;
    cp[3] = rev ? a0 : a3;
}

inline float fpCoreEdgeLen(StructuredBuffer<float4> edgeTables, uint packed) {
    return edgeTables[(packed >> 1u) * FP_EDGE_STRIDE].w;
}

inline float fpCoreArcToBez(StructuredBuffer<float4> edgeTables, uint packed, float sIn) {
    float s = clamp(sIn, 0.0f, 1.0f);
    if (s <= 0.0f) return 0.0f;
    if (s >= 1.0f) return 1.0f;
    uint eb = (packed >> 1u) * FP_EDGE_STRIDE;
    if (edgeTables[eb + 2u].w > 0.5f) return s;
    bool rev       = (packed & 1u) != 0u;
    bool canonFlip = edgeTables[eb + 1u].w > 0.5f;
    bool flipQuery = (rev != canonFlip);
    float tgt = flipQuery ? (1.0f - s) : s;
    uint lo = 0u;
    uint hi = FP_RMF_N;
    for (uint step = 0u; step < 4u; ++step) {
        uint mid = (lo + hi) >> 1u;
        if (edgeTables[eb + 4u + mid].w <= tgt) lo = mid; else hi = mid;
    }
    float c0 = edgeTables[eb + 4u + lo].w;
    float c1 = edgeTables[eb + 4u + hi].w;
    float frac = (c1 > c0 + 1e-12f) ? ((tgt - c0) / (c1 - c0)) : 0.0f;
    float tc = (float(lo) + frac) / float(FP_RMF_N);
    return flipQuery ? (1.0f - tc) : tc;
}

inline float3 fpCoreEvalEdgeExact(StructuredBuffer<float4> edgeTables, uint pack, float sArc) {
    float3 e[4];
    fpCoreLoadEdgePts(edgeTables, pack, e);
    if (sArc <= 1e-6f) return e[0];
    if (sArc >= 1.0f - 1e-6f) return e[3];
    return fpBezEval(e[0], e[1], e[2], e[3], fpCoreArcToBez(edgeTables, pack, sArc));
}

// Canonical intrinsic-edge Bezier evaluator for per-alias shared patch boundary seams.
// Evaluating strictly in the edge's intrinsic a0->a3 orientation with dyadic 2^14 snapping
// eliminates 1-ULP (k/N vs 1-(N-k)/N) and reversed-anchor endpoint mismatches across adjacent cells.
inline float3 fpCoreEvalEdgeCanonicalArc(StructuredBuffer<float4> edgeTables, uint packed, float sIn) {
    uint eb        = (packed >> 1u) * FP_EDGE_STRIDE;
    bool rev       = (packed & 1u) != 0u;
    bool canonFlip = edgeTables[eb + 1u].w > 0.5f;
    float3 a0 = edgeTables[eb + 0u].xyz;
    float3 a1 = edgeTables[eb + 1u].xyz;
    float3 a2 = edgeTables[eb + 2u].xyz;
    float3 a3 = edgeTables[eb + 3u].xyz;
    float sEdge = rev ? (1.0f - clamp(sIn, 0.0f, 1.0f)) : clamp(sIn, 0.0f, 1.0f);
    if (sEdge <= 1e-6f) return a0;
    if (sEdge >= 1.0f - 1e-6f) return a3;
    sEdge = round(sEdge * 16384.0f) * (1.0f / 16384.0f);
    float tEdge = sEdge;
    if (edgeTables[eb + 2u].w <= 0.5f) {
        float tgt = canonFlip ? (1.0f - sEdge) : sEdge;
        uint lo = 0u;
        uint hi = FP_RMF_N;
        for (uint step = 0u; step < 4u; ++step) {
            uint mid = (lo + hi) >> 1u;
            if (edgeTables[eb + 4u + mid].w <= tgt) lo = mid; else hi = mid;
        }
        float c0 = edgeTables[eb + 4u + lo].w;
        float c1 = edgeTables[eb + 4u + hi].w;
        float frac = (c1 > c0 + 1e-12f) ? ((tgt - c0) / (c1 - c0)) : 0.0f;
        float tc = (float(lo) + frac) / float(FP_RMF_N);
        tEdge = canonFlip ? (1.0f - tc) : tc;
    }
    return fpBezEval(a0, a1, a2, a3, tEdge);
}

inline FpRMFQuery fpCoreQueryRMF(StructuredBuffer<float4> edgeTables, uint packed, float tIn) {
    uint eb        = (packed >> 1u) * FP_EDGE_STRIDE;
    bool rev       = (packed & 1u) != 0u;
    bool canonFlip = edgeTables[eb + 1u].w > 0.5f;
    float t        = clamp(tIn, 0.0f, 1.0f);
    bool flipQuery = (rev != canonFlip);
    float tc       = flipQuery ? (1.0f - t) : t;
    float x        = tc * float(FP_RMF_N);
    uint idx       = min(FP_RMF_N - 1u, uint(floor(x)));
    float frac     = x - float(idx);
    float4 s0      = edgeTables[eb + 4u + idx];
    float4 s1      = edgeTables[eb + 4u + idx + 1u];
    float3 cp[4];
    fpCoreLoadEdgePts(edgeTables, packed, cp);
    float3 tv   = fpBezTangent(cp[0], cp[1], cp[2], cp[3], t);
    float3 rRaw = lerp(s0.xyz, s1.xyz, frac);
    float3 rv   = fpSafeUnit(rRaw - tv * dot(rRaw, tv));
    float3 sv   = cross(tv, rv);
    float cf    = lerp(s0.w, s1.w, frac);
    FpRMFQuery q;
    q.t = tv;
    q.r = rv;
    q.s = sv;
    q.f = flipQuery ? (1.0f - cf) : cf;
    return q;
}

inline FpCrossSample fpCoreEvalCross(StructuredBuffer<float4> edgeTables, uint packed,
                                     float4 p0, float4 p1, float4 p2, float t) {
    FpRMFQuery q = fpCoreQueryRMF(edgeTables, packed, t);
    float g0 = p0.x, g1 = p0.y, phi0 = p0.z, dPhi = p0.w;
    float3 d0Dir = p1.xyz;
    float wWorld = p1.w;
    float3 d1Dir = p2.xyz;
    float phi = phi0 + q.f * dPhi;
    float3 rB = q.r * cos(phi) + q.s * sin(phi);
    float sn0 = sin(g0), sn1 = sin(g1);
    float cg, sg;
    if (sn0 >= 1e-6f && sn1 >= 1e-6f) {
        float num = (1.0f - q.f) * cos(g0) * sn1 + q.f * cos(g1) * sn0;
        float s01 = sn0 * sn1;
        float hyp = max(1e-12f, sqrt(num * num + s01 * s01));
        cg = num / hyp;
        sg = s01 / hyp;
    } else {
        float g = g0 + q.f * (g1 - g0);
        cg = cos(g);
        sg = sin(g);
    }
    float3 dB = q.t * cg + rB * sg;
    FpCrossSample cs;
    if (wWorld <= 1e-6f) { cs.d = dB; cs.R = rB; cs.T = q.t; cs.f = q.f; return cs; }
    float3 dW = fpSlerpDir(d0Dir, d1Dir, q.f, d0Dir + d1Dir);
    float3 rW = fpSafeUnit(dW - q.t * dot(dW, q.t));
    if (wWorld >= 1.0f - 1e-6f) { cs.d = dW; cs.R = rW; cs.T = q.t; cs.f = q.f; return cs; }
    float3 R = fpAngularBlendDir(rB, rW, wWorld);
    float3 dMix = fpAngularBlendDir(dB, dW, wWorld);
    float dT = dot(dMix, q.t);
    float dR = max(0.0f, dot(dMix, R));
    float3 proj = q.t * dT + R * dR;
    cs.d = (length(proj) > 1e-6f) ? fpSafeUnit(proj) : R;
    cs.R = R;
    cs.T = q.t;
    cs.f = q.f;
    return cs;
}

inline FpCrossBuild fpCoreBuildCrossParams(StructuredBuffer<float4> edgeTables, uint packed,
                                           float3 d0Dir, float3 d1Dir, float3 fallbackInward,
                                           bool allowWorld) {
    FpRMFQuery f0 = fpCoreQueryRMF(edgeTables, packed, 0.0f);
    FpRMFQuery f1 = fpCoreQueryRMF(edgeTables, packed, 1.0f);
    float g0 = acos(clamp(dot(d0Dir, f0.t), -1.0f, 1.0f));
    float g1 = acos(clamp(dot(d1Dir, f1.t), -1.0f, 1.0f));
    float3 n0pRaw = fpPerpVec(d0Dir, f0.t);
    float3 n1pRaw = fpPerpVec(d1Dir, f1.t);
    float l0 = length(n0pRaw), l1 = length(n1pRaw);
    float phi0 = 0.0f, dPhi = 0.0f;
    if (l0 > 1e-5f && l1 > 1e-5f) {
        float3 n0p = n0pRaw / l0;
        float3 n1p = n1pRaw / l1;
        phi0 = atan2(dot(n0p, f0.s), dot(n0p, f0.r));
        dPhi = atan2(dot(n1p, f1.s), dot(n1p, f1.r)) - phi0;
        if (dPhi > FP_PI)   dPhi -= 2.0f * FP_PI;
        if (dPhi <= -FP_PI) dPhi += 2.0f * FP_PI;
    } else if (l0 > 1e-5f) {
        float3 n0p = n0pRaw / l0;
        phi0 = atan2(dot(n0p, f0.s), dot(n0p, f0.r));
        g1   = FP_PI * 0.5f;
    } else if (l1 > 1e-5f) {
        float3 n1p = n1pRaw / l1;
        phi0 = atan2(dot(n1p, f1.s), dot(n1p, f1.r));
        g0   = FP_PI * 0.5f;
    } else {
        FpRMFQuery fm = fpCoreQueryRMF(edgeTables, packed, 0.5f);
        float3 cp[4];
        fpCoreLoadEdgePts(edgeTables, packed, cp);
        float3 hint = fpPerpVec(lerp(cp[0], cp[3], 0.5f) - fpBezEval(cp[0], cp[1], cp[2], cp[3], 0.5f), fm.t);
        if (length(hint) < 1e-6f) hint = fpPerpVec(fallbackInward, fm.t);
        if (length(hint) > 1e-6f) {
            hint = fpSafeUnit(hint);
            phi0 = atan2(dot(hint, fm.s), dot(hint, fm.r));
        }
        g0 = FP_PI * 0.5f;
        g1 = FP_PI * 0.5f;
    }
    float wWorld = 0.0f;
    if (allowWorld && l0 > 1e-5f && l1 > 1e-5f) {
        float3 d0B1 = f1.t * cos(g0) + (f1.r * cos(phi0) + f1.s * sin(phi0)) * sin(g0);
        float eW = acos(clamp(dot(d0Dir, d1Dir), -1.0f, 1.0f));
        float eB = acos(clamp(dot(d0B1, d1Dir), -1.0f, 1.0f));
        if (eB > 1e-5f && eW < 0.35f && eW < 0.45f * eB) {
            float minWorldSin = 1.0f;
            for (uint i = 1u; i < 8u; ++i) {
                FpRMFQuery qt = fpCoreQueryRMF(edgeTables, packed, float(i) * 0.125f);
                float3 wt = fpSlerpDir(d0Dir, d1Dir, qt.f, d0Dir + d1Dir);
                minWorldSin = min(minWorldSin, length(cross(wt, qt.t)));
            }
            if (minWorldSin > 0.15f) {
                float ratio = eW / (eB + 1e-12f);
                wWorld = (1.0f - fpS5((ratio - 0.15f) / 0.30f))
                       * (1.0f - fpS5((eW - 0.12f) / 0.23f))
                       * fpS5((minWorldSin - 0.15f) / 0.25f);
            }
        }
    }
    FpCrossBuild cb;
    cb.p0 = float4(g0, g1, phi0, dPhi);
    cb.p1 = float4(d0Dir, wWorld);
    cb.p2 = float4(d1Dir, 0.0f);
    return cb;
}

// =============================================================================
// PASS 2: Cross-Field & Patch Packet Preparation (FP_CELL_STRIDE = 36)
// =============================================================================

inline bool fpCorePrepareRevolution(RWStructuredBuffer<float4> cellPackets, uint base, float signFlip,
                                    uint side, float3 a[4], float3 arc[4], float3 b[4], float3 back[4]) {
    FpRevolution rev = fpDetectRevolution(signFlip, side, fpToCubic(a), fpToCubic(arc), fpToCubic(b), fpToCubic(back));
    if (!rev.ok) return false;
    cellPackets[base]      = rev.hdr;
    cellPackets[base + 1u] = rev.axis;
    return true;
}

inline void fpCorePrepCell(StructuredBuffer<float4> edgeTables,
                           StructuredBuffer<uint4> cellDefs,
                           RWStructuredBuffer<float4> cellPackets,
                           uint ci) {
    uint4 d0 = cellDefs[ci * 2u];
    uint4 d1 = cellDefs[ci * 2u + 1u];
    uint sides = d0.x;
    uint flags = d0.y;
    float flipSign = ((flags & 1u) != 0u) ? -1.0f : 1.0f;
    uint base = ci * FP_CELL_STRIDE;

    if (sides == 6u) {
        float3 eA[4], eB[4], eC[4];
        fpCoreLoadEdgePts(edgeTables, d0.z, eA);
        fpCoreLoadEdgePts(edgeTables, d0.w, eB);
        fpCoreLoadEdgePts(edgeTables, d1.x, eC);
        float3 p0 = fpBezEval(eA[0], eA[1], eA[2], eA[3], float(d1.y) * (1.0f / 65535.0f));
        float3 p1 = fpBezEval(eB[0], eB[1], eB[2], eB[3], float(d1.z) * (1.0f / 65535.0f));
        float3 p2 = fpBezEval(eC[0], eC[1], eC[2], eC[3], float(d1.w) * (1.0f / 65535.0f));
        float3 n  = fpSafeNorm(cross(p1 - p0, p2 - p0)) * flipSign;
        cellPackets[base + 0u] = float4(n, flipSign);
        return;
    }

    uint ePack[5] = { d0.z, d0.w, d1.x, d1.y, d1.z };
    float3 center = float3(0.0f, 0.0f, 0.0f);
    for (uint k = 0u; k < sides; ++k) {
        float3 cp[4];
        fpCoreLoadEdgePts(edgeTables, ePack[k], cp);
        center += cp[0];
    }
    center /= float(sides);

    // Exact translation, ruled, revolution, and Coons quad shortcuts.
    if (sides == 4u) {
        float3 e0[4], e1[4], e2[4], e3[4];
        fpCoreLoadEdgePts(edgeTables, ePack[0], e0);
        fpCoreLoadEdgePts(edgeTables, ePack[1], e1);
        fpCoreLoadEdgePts(edgeTables, ePack[2], e2);
        fpCoreLoadEdgePts(edgeTables, ePack[3], e3);
        float3 trD0 = e2[3] - e0[0];
        float  trS0 = max(length(trD0), max(length(e0[3] - e0[0]), 1e-12f));
        bool isTrans = true;
        for (uint j = 0u; j < 4u; ++j) {
            if (length((e2[3u - j] - e0[j]) - trD0) > 1e-4f * trS0) isTrans = false;
        }
        float3 trD1 = e3[3] - e1[0];
        float  trS1 = max(length(trD1), max(length(e1[3] - e1[0]), 1e-12f));
        for (uint j = 0u; j < 4u; ++j) {
            if (length((e3[3u - j] - e1[j]) - trD1) > 1e-4f * trS1) isTrans = false;
        }
        if (isTrans) {
            cellPackets[base + 0u] = float4(flipSign, 1.0f, 0.0f, 0.0f);
            cellPackets[base + 1u] = float4(e0[3], 0.0f);
            return;
        }
        float4 wR0 = fpLineWeights(fpToCubic(e1));
        float3 e3Rev[4] = { e3[3], e3[2], e3[1], e3[0] };
        float4 wL0 = fpLineWeights(fpToCubic(e3Rev));
        if (wR0.x > 0.5f && wL0.x > 0.5f && abs(wR0.y - wL0.y) < 1e-4f && abs(wR0.z - wL0.z) < 1e-4f) {
            cellPackets[base + 0u] = float4(flipSign, 2.0f, 0.0f, 0.0f);
            cellPackets[base + 1u] = float4(wR0.y, wR0.z, 0.0f, 0.0f);
            return;
        }
        float4 wR1 = fpLineWeights(fpToCubic(e2));
        float3 e0Rev[4] = { e0[3], e0[2], e0[1], e0[0] };
        float4 wL1 = fpLineWeights(fpToCubic(e0Rev));
        if (wR1.x > 0.5f && wL1.x > 0.5f && abs(wR1.y - wL1.y) < 1e-4f && abs(wR1.z - wL1.z) < 1e-4f) {
            cellPackets[base + 0u] = float4(flipSign, 2.0f, 1.0f, 0.0f);
            cellPackets[base + 1u] = float4(wR1.y, wR1.z, 0.0f, 0.0f);
            return;
        }
        if (fpCorePrepareRevolution(cellPackets, base, flipSign, 0u, e0, e1, e2, e3)) return;
        if (fpCorePrepareRevolution(cellPackets, base, flipSign, 1u, e1, e2, e3, e0)) return;
        if (d1.w == 1u) {
            cellPackets[base] = float4(flipSign, 5.0f, 0.0f, 0.0f);
            return;
        }
    }

    // Shared cross-field build loop (runtime bound prevents DXC unroll bloat).
    FpCrossBuild cbs[5];
    float3 d0Vecs[5];
    float3 d1Vecs[5];
    bool   d0H[5];
    bool   d1H[5];
    float3 vNorms[5];
    bool allowWorld = (sides != 2u);

    for (uint k = 0u; k < sides; ++k) {
        float3 cur[4], prev[4], next[4];
        fpCoreLoadEdgePts(edgeTables, ePack[k], cur);
        fpCoreLoadEdgePts(edgeTables, ePack[(k + sides - 1u) % sides], prev);
        fpCoreLoadEdgePts(edgeTables, ePack[(k + 1u) % sides], next);
        float pCh = max(1e-12f, length(prev[3] - prev[0]));
        float nCh = max(1e-12f, length(next[3] - next[0]));
        float3 d0V = -fpBezDeriv(prev[0], prev[1], prev[2], prev[3], 1.0f);
        float3 d1V =  fpBezDeriv(next[0], next[1], next[2], next[3], 0.0f);
        bool has0 = length(d0V) > 1e-6f * pCh;
        bool has1 = length(d1V) > 1e-6f * nCh;
        float3 tPrev = -fpBezTangent(prev[0], prev[1], prev[2], prev[3], 1.0f);
        float3 tNext =  fpBezTangent(next[0], next[1], next[2], next[3], 0.0f);
        float3 d0Dir = has0 ? fpSafeUnit(d0V) : tPrev;
        float3 d1Dir = has1 ? fpSafeUnit(d1V) : tNext;
        d0Vecs[k] = d0V;
        d1Vecs[k] = d1V;
        d0H[k]    = has0;
        d1H[k]    = has1;
        if (sides == 5u) {
            float3 tCur = fpBezTangent(cur[0], cur[1], cur[2], cur[3], 0.0f);
            vNorms[k] = fpSafeUnit(cross(tCur, tPrev));
        }
        cbs[k] = fpCoreBuildCrossParams(edgeTables, ePack[k], d0Dir, d1Dir,
                                        center - fpBezEval(cur[0], cur[1], cur[2], cur[3], 0.5f),
                                        allowWorld);
    }

    if (sides == 4u) {
        float Lu = 0.5f * (fpCoreEdgeLen(edgeTables, ePack[0]) + fpCoreEdgeLen(edgeTables, ePack[2]));
        float Lv = 0.5f * (fpCoreEdgeLen(edgeTables, ePack[1]) + fpCoreEdgeLen(edgeTables, ePack[3]));
        cellPackets[base + 0u] = float4(flipSign, 0.0f, Lu, Lv);
        for (uint k = 0u; k < sides; ++k) {
            float3 cur[4], opp[4];
            fpCoreLoadEdgePts(edgeTables, ePack[k], cur);
            fpCoreLoadEdgePts(edgeTables, ePack[(k + 2u) % 4u], opp);
            float id0  = fpIdealSpeed(opp[3] - cur[0], cbs[k].p1.xyz);
            float id1  = fpIdealSpeed(opp[0] - cur[3], cbs[k].p2.xyz);
            float tau0 = (d0H[k] && id0 > 1e-6f) ? (length(d0Vecs[k]) / max(id0, 1e-12f)) : 1.0f;
            float tau1 = (d1H[k] && id1 > 1e-6f) ? (length(d1Vecs[k]) / max(id1, 1e-12f)) : 1.0f;
            uint sb = base + 1u + k * 4u;
            cellPackets[sb + 0u] = cbs[k].p0;
            cellPackets[sb + 1u] = cbs[k].p1;
            cellPackets[sb + 2u] = float4(cbs[k].p2.xyz, tau0);
            cellPackets[sb + 3u] = float4(tau1, 0.0f, 0.0f, 0.0f);
        }
        return;
    }

    if (sides == 3u) {
        float smoothC[3] = { 0.0f, 0.0f, 0.0f };
        for (uint vIdx = 0u; vIdx < sides; ++vIdx) {
            float3 prev[4], next[4];
            fpCoreLoadEdgePts(edgeTables, ePack[(vIdx + 2u) % 3u], prev);
            fpCoreLoadEdgePts(edgeTables, ePack[vIdx], next);
            float c = dot(-fpBezTangent(prev[0], prev[1], prev[2], prev[3], 1.0f),
                           fpBezTangent(next[0], next[1], next[2], next[3], 0.0f));
            smoothC[vIdx] = (c < -0.92f) ? fpS5((-0.92f - c) / 0.075f) : 0.0f;
        }
        int smoothApex = -1;
        float maxSC = 0.0f;
        for (uint i = 0u; i < 3u; ++i) {
            if (smoothC[i] > maxSC) { maxSC = smoothC[i]; smoothApex = int(i); }
        }
        float apexBlend = 0.0f;
        if (smoothApex >= 0) {
            uint a = uint(smoothApex);
            if (max(smoothC[(a + 1u) % 3u], smoothC[(a + 2u) % 3u]) < 0.2f) apexBlend = maxSC;
        }
        cellPackets[base + 0u] = float4(flipSign, float(smoothApex), apexBlend, 0.0f);
        for (uint k = 0u; k < sides; ++k) {
            float3 cur[4], prev[4], next[4];
            fpCoreLoadEdgePts(edgeTables, ePack[k], cur);
            fpCoreLoadEdgePts(edgeTables, ePack[(k + 2u) % 3u], prev);
            fpCoreLoadEdgePts(edgeTables, ePack[(k + 1u) % 3u], next);
            float pCh = max(1e-12f, length(prev[3] - prev[0]));
            float nCh = max(1e-12f, length(next[3] - next[0]));
            float3 oppV = prev[0];
            float3 c0 = oppV - cur[0];
            float3 c1 = oppV - cur[3];
            float id0  = fpIdealSpeed(c0, cbs[k].p1.xyz);
            float id1  = fpIdealSpeed(c1, cbs[k].p2.xyz);
            float tau0 = (d0H[k] && id0 > 1e-6f) ? (length(d0Vecs[k]) / max(id0, 1e-12f)) : 1.0f;
            float tau1 = (d1H[k] && id1 > 1e-6f) ? (length(d1Vecs[k]) / max(id1, 1e-12f)) : 1.0f;
            float3 arr0Vec = -fpBezDeriv(prev[0], prev[1], prev[2], prev[3], 0.0f);
            float3 arr1Vec =  fpBezDeriv(next[0], next[1], next[2], next[3], 1.0f);
            bool a0Has = length(arr0Vec) > 1e-6f * pCh;
            bool a1Has = length(arr1Vec) > 1e-6f * nCh;
            float3 arr0Dir = a0Has ? fpSafeUnit(arr0Vec) : -fpBezTangent(prev[0], prev[1], prev[2], prev[3], 0.0f);
            float3 arr1Dir = a1Has ? fpSafeUnit(arr1Vec) :  fpBezTangent(next[0], next[1], next[2], next[3], 1.0f);
            float aid0  = fpIdealSpeed(-c0, -arr0Dir);
            float aid1  = fpIdealSpeed(-c1, -arr1Dir);
            float atau0 = (a0Has && aid0 > 1e-6f) ? (length(arr0Vec) / max(aid0, 1e-12f)) : 1.0f;
            float atau1 = (a1Has && aid1 > 1e-6f) ? (length(arr1Vec) / max(aid1, 1e-12f)) : 1.0f;
            uint sb = base + 1u + k * 6u;
            cellPackets[sb + 0u] = cbs[k].p0;
            cellPackets[sb + 1u] = cbs[k].p1;
            cellPackets[sb + 2u] = float4(cbs[k].p2.xyz, tau0);
            cellPackets[sb + 3u] = float4(arr0Dir, tau1);
            cellPackets[sb + 4u] = float4(arr1Dir, atau0);
            cellPackets[sb + 5u] = float4(oppV, atau1);
        }
        return;
    }

    if (sides == 2u) {
        cellPackets[base + 0u] = float4(flipSign, 0.0f, 0.0f, 0.0f);
        for (uint k = 0u; k < sides; ++k) {
            uint sb = base + 1u + k * 4u;
            cellPackets[sb + 0u] = cbs[k].p0;
            cellPackets[sb + 1u] = cbs[k].p1;
            cellPackets[sb + 2u] = cbs[k].p2;
            cellPackets[sb + 3u] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        }
        return;
    }

    if (sides == 5u) {
        cellPackets[base + 0u] = float4(flipSign, 0.0f, 0.0f, 0.0f);
        FpCrossSample midCross[5];
        for (uint k = 0u; k < sides; ++k) {
            midCross[k] = fpCoreEvalCross(edgeTables, ePack[k], cbs[k].p0, cbs[k].p1, cbs[k].p2, 0.5f);
        }
        for (uint k = 0u; k < sides; ++k) {
            float3 cur[4], prev[4], next[4], opp0[4], opp1[4];
            fpCoreLoadEdgePts(edgeTables, ePack[k], cur);
            fpCoreLoadEdgePts(edgeTables, ePack[(k + 4u) % 5u], prev);
            fpCoreLoadEdgePts(edgeTables, ePack[(k + 1u) % 5u], next);
            uint opp0Idx = (k + 3u) % 5u;
            uint opp1Idx = (k + 2u) % 5u;
            fpCoreLoadEdgePts(edgeTables, ePack[opp0Idx], opp0);
            fpCoreLoadEdgePts(edgeTables, ePack[opp1Idx], opp1);
            float3 P0 = opp0[3];
            float3 P1 = fpBezEval(opp0[0], opp0[1], opp0[2], opp0[3], 0.5f);
            float3 P2 = opp0[0];
            float3 P3 = fpBezEval(opp1[0], opp1[1], opp1[2], opp1[3], 0.5f);
            float3 P4 = opp1[0];
            float pCh = max(1e-12f, length(prev[3] - prev[0]));
            float nCh = max(1e-12f, length(next[3] - next[0]));
            float3 arr0Vec = -fpBezDeriv(prev[0], prev[1], prev[2], prev[3], 0.0f);
            float3 arr1Vec =  fpBezDeriv(next[0], next[1], next[2], next[3], 1.0f);
            bool a0Has = length(arr0Vec) > 1e-6f * pCh;
            bool a1Has = length(arr1Vec) > 1e-6f * nCh;
            float3 D0 = a0Has ? fpSafeUnit(arr0Vec) : -fpBezTangent(prev[0], prev[1], prev[2], prev[3], 0.0f);
            float3 D4 = a1Has ? fpSafeUnit(arr1Vec) :  fpBezTangent(next[0], next[1], next[2], next[3], 1.0f);
            FpCrossSample fOpp0 = midCross[opp0Idx];
            FpCrossSample fOpp1 = midCross[opp1Idx];
            float3 D1 = -fpAimInPlane(fpBezEval(cur[0], cur[1], cur[2], cur[3], 0.25f) - P1, fOpp0.T, fOpp0.R);
            float3 D3 = -fpAimInPlane(fpBezEval(cur[0], cur[1], cur[2], cur[3], 0.75f) - P3, fOpp1.T, fOpp1.R);
            float3 vn = vNorms[opp0Idx];
            float3 cm = P2 - fpBezEval(cur[0], cur[1], cur[2], cur[3], 0.5f);
            float3 avgR = fOpp0.R + fOpp1.R;
            float3 smoothFallback = (length(avgR) > 1e-4f) ? fpSafeUnit(-avgR) : fpSafeUnit(D0 + D4);
            float3 D2 = (length(vn) > 0.5f) ? fpSafeUnit(fpPerpVec(cm, vn)) : smoothFallback;
            if (dot(D2, cm) < 0.0f) D2 = -D2;
            float3 c0 = P0 - cur[0];
            float3 c1 = P4 - cur[3];
            float id0  = fpIdealSpeed(c0, cbs[k].p1.xyz);
            float id1  = fpIdealSpeed(c1, cbs[k].p2.xyz);
            float tau0 = (d0H[k] && id0 > 1e-6f) ? (length(d0Vecs[k]) / max(id0, 1e-12f)) : 1.0f;
            float tau1 = (d1H[k] && id1 > 1e-6f) ? (length(d1Vecs[k]) / max(id1, 1e-12f)) : 1.0f;
            float aid0  = fpIdealSpeed(-c0, -D0);
            float aid1  = fpIdealSpeed(-c1, -D4);
            float atau0 = (a0Has && aid0 > 1e-6f) ? (length(arr0Vec) / max(aid0, 1e-12f)) : 1.0f;
            float atau1 = (a1Has && aid1 > 1e-6f) ? (length(arr1Vec) / max(aid1, 1e-12f)) : 1.0f;
            uint sb = base + 1u + k * 6u;
            cellPackets[sb + 0u] = cbs[k].p0;
            cellPackets[sb + 1u] = cbs[k].p1;
            cellPackets[sb + 2u] = float4(cbs[k].p2.xyz, tau0);
            cellPackets[sb + 3u] = float4(D1, tau1);
            cellPackets[sb + 4u] = float4(D2, atau0);
            cellPackets[sb + 5u] = float4(D3, atau1);
        }
    }
}

// =============================================================================
// PASS 3: CAD Grid Grading & Patch Position / Normal Evaluation
// =============================================================================

inline uint fpCoreCellEdge(StructuredBuffer<uint4> cellDefs, uint ci, uint k) {
    uint4 d0 = cellDefs[ci * 2u];
    uint4 d1 = cellDefs[ci * 2u + 1u];
    if (k == 0u) return d0.z;
    if (k == 1u) return d0.w;
    if (k == 2u) return d1.x;
    if (k == 3u) return d1.y;
    return d1.z;
}

inline float3 fpCoreGridStart(StructuredBuffer<float4> edgeTables, uint pack) {
    float3 e[4];
    fpCoreLoadEdgePts(edgeTables, pack, e);
    return fpSafeNorm(e[1] - e[0]);
}

inline float fpCoreEdgeFraction(StructuredBuffer<float4> edgeTables,
                                StructuredBuffer<uint4> aliasTasks,
                                uint aliasCount,
                                uint pack,
                                float q) {
    uint id = pack >> 1u;
    uint4 edgeInfo = aliasTasks[aliasCount + id / 2u];
    uint k = (id & 1u) * 2u;
    uint n = edgeInfo[k + 1u];
    if (n <= 1u || q <= 0.0f || q >= 1.0f) return q;
    bool rev = (pack & 1u) != 0u;
    float z = (rev ? (1.0f - q) : q) * float(n);
    uint j = min(uint(z), n - 1u);
    uint offset = edgeInfo[k] + j;
    float a = (j > 0u) ? asfloat(aliasTasks[(offset - 1u) / 4u][(offset - 1u) % 4u]) : 0.0f;
    float b = (j + 1u < n) ? asfloat(aliasTasks[offset / 4u][offset % 4u]) : 1.0f;
    float t = fpEdgeKnotBlend(a, b, z, j);
    uint eb = id * FP_EDGE_STRIDE;
    if (edgeTables[eb + 2u].w > 0.5f) return rev ? (1.0f - t) : t;
    bool flipped = edgeTables[eb + 1u].w > 0.5f;
    float x = (flipped ? (1.0f - t) : t) * float(FP_RMF_N);
    uint i = min(uint(x), FP_RMF_N - 1u);
    return fpRmfArcFromTable(edgeTables[eb + 4u + i].w, edgeTables[eb + 5u + i].w, x - float(i), rev, flipped);
}

inline float2 fpCoreGridTriangle(StructuredBuffer<float4> edgeTables,
                                 StructuredBuffer<uint4> aliasTasks,
                                 uint aliasCount,
                                 uint3 edges,
                                 float u,
                                 float v) {
    float3 b = float3(1.0f - u - v, u, v);
    float3 mid = float3(fpCoreEdgeFraction(edgeTables, aliasTasks, aliasCount, edges.x, 0.5f),
                        fpCoreEdgeFraction(edgeTables, aliasTasks, aliasCount, edges.y, 0.5f),
                        fpCoreEdgeFraction(edgeTables, aliasTasks, aliasCount, edges.z, 0.5f));
    FpTriCorner corner = fpGridTriCorner(mid);
    float3 result = b;
    if (corner.strength < 1.0f) {
        float3 q = fpGridTriSymQ(b);
        float3 f = float3(fpCoreEdgeFraction(edgeTables, aliasTasks, aliasCount, edges.x, q.x),
                          fpCoreEdgeFraction(edgeTables, aliasTasks, aliasCount, edges.y, q.y),
                          fpCoreEdgeFraction(edgeTables, aliasTasks, aliasCount, edges.z, q.z));
        result = fpGridTriSymBlend(b, q, f);
    }
    if (corner.strength > 0.0f) {
        float r = b[corner.left] + b[corner.right];
        float q = fpCoreEdgeFraction(edgeTables, aliasTasks, aliasCount, edges[corner.left], b[corner.right] / max(r, 1e-8f));
        float fK = fpCoreEdgeFraction(edgeTables, aliasTasks, aliasCount, edges[corner.k], r);
        float fR = fpCoreEdgeFraction(edgeTables, aliasTasks, aliasCount, edges[corner.right], 1.0f - r);
        float3 row = fpGridTriRailRow(corner.k, q, fK, fR,
                                      fpCoreGridStart(edgeTables, edges[corner.k]),
                                      fpCoreGridStart(edgeTables, edges[corner.right] ^ 1u));
        result = lerp(result, row, corner.strength);
    }
    return result.yz;
}

inline float2 fpCoreGradePatchGrid(StructuredBuffer<float4> edgeTables,
                                   StructuredBuffer<uint4> aliasTasks,
                                   StructuredBuffer<uint4> cellDefs,
                                   uint aliasCount,
                                   uint ci,
                                   uint4 def0,
                                   float u,
                                   float v) {
    uint sides = def0.x;
    float2 uv = float2(u, v);
    if ((def0.y & 2u) != 0u && u > 0.0f && v > 0.0f) {
        uint4 d0 = def0;
        uint4 d1 = cellDefs[ci * 2u + 1u];
        if (sides == 4u && u < 1.0f && v < 1.0f) {
            if ((d0.y & 4u) != 0u) {
                uint2 rails = fpSparseQuadRails(d0.y, uint4(d0.z, d0.w, d1.x, d1.y));
                float2 knots = float2(fpCoreEdgeFraction(edgeTables, aliasTasks, aliasCount, rails.x, u),
                                      fpCoreEdgeFraction(edgeTables, aliasTasks, aliasCount, rails.y, v));
                uv = fpGradeSparseQuad(d0.y, uv, knots);
            } else {
                uv.x = lerp(fpCoreEdgeFraction(edgeTables, aliasTasks, aliasCount, d0.z, u),
                            1.0f - fpCoreEdgeFraction(edgeTables, aliasTasks, aliasCount, d1.x, 1.0f - u), v);
                uv.y = lerp(1.0f - fpCoreEdgeFraction(edgeTables, aliasTasks, aliasCount, d1.y, 1.0f - v),
                            fpCoreEdgeFraction(edgeTables, aliasTasks, aliasCount, d0.w, v), u);
            }
        } else if (sides == 3u && u + v < 1.0f) {
            uv = fpCoreGridTriangle(edgeTables, aliasTasks, aliasCount, uint3(d0.z, d0.w, d1.x), u, v);
        }
    }
    return uv;
}

inline float3 fpCoreEvalQuadRibbonDir(StructuredBuffer<float4> edgeTables,
                                      StructuredBuffer<uint4> cellDefs,
                                      StructuredBuffer<float4> cellPackets,
                                      uint ci, uint base, uint sideA, uint sideB,
                                      bool flipAxis, float pArc, float s) {
    float p = flipAxis ? (1.0f - clamp(pArc, 0.0f, 1.0f)) : clamp(pArc, 0.0f, 1.0f);
    float3 pts[2];
    float3 dirs[2];
    float  taus[2];
    for (uint end = 0u; end < 2u; ++end) {
        uint side  = (end == 1u) ? sideB : sideA;
        float qArc = (end == 1u) ? (1.0f - p) : p;
        uint pack  = fpCoreCellEdge(cellDefs, ci, side);
        float tE   = fpCoreArcToBez(edgeTables, pack, qArc);
        float3 cp[4];
        fpCoreLoadEdgePts(edgeTables, pack, cp);
        pts[end] = fpBezEval(cp[0], cp[1], cp[2], cp[3], tE);
        uint sb = base + 1u + side * 4u;
        FpCrossSample c = fpCoreEvalCross(edgeTables, pack, cellPackets[sb + 0u], cellPackets[sb + 1u], cellPackets[sb + 2u], tE);
        dirs[end] = c.d;
        taus[end] = lerp(cellPackets[sb + 2u].w, cellPackets[sb + 3u].x, c.f);
    }
    float3 chord = pts[1] - pts[0];
    float mA = taus[0] * fpIdealSpeed(chord, dirs[0]);
    float mB = taus[1] * fpIdealSpeed(-chord, dirs[1]);
    return fpHermiteEval(pts[0], pts[1], dirs[0] * mA, -dirs[1] * mB, s);
}

inline float3 fpCoreEvalQuadPos(StructuredBuffer<float4> edgeTables,
                                StructuredBuffer<uint4> cellDefs,
                                StructuredBuffer<float4> cellPackets,
                                uint ci, uint base, float u, float v) {
    if (v <= 1e-6f || u >= 1.0f - 1e-6f || v >= 1.0f - 1e-6f || u <= 1e-6f) {
        uint side = 0u;
        float sArc = u;
        if (v <= 1e-6f)             { side = 0u; sArc = u; }
        else if (u >= 1.0f - 1e-6f) { side = 1u; sArc = v; }
        else if (v >= 1.0f - 1e-6f) { side = 2u; sArc = 1.0f - u; }
        else                        { side = 3u; sArc = 1.0f - v; }
        return fpCoreEvalEdgeExact(edgeTables, fpCoreCellEdge(cellDefs, ci, side), sArc);
    }
    float4 hdr = cellPackets[base + 0u];
    uint mode = uint(hdr.y + 0.5f);
    if (mode == 1u) {
        uint pack0 = fpCoreCellEdge(cellDefs, ci, 0u);
        uint pack1 = fpCoreCellEdge(cellDefs, ci, 1u);
        float3 e0[4], e1[4];
        fpCoreLoadEdgePts(edgeTables, pack0, e0);
        fpCoreLoadEdgePts(edgeTables, pack1, e1);
        return fpBezEval(e0[0], e0[1], e0[2], e0[3], fpCoreArcToBez(edgeTables, pack0, u))
             + (fpBezEval(e1[0], e1[1], e1[2], e1[3], fpCoreArcToBez(edgeTables, pack1, v))
             - cellPackets[base + 1u].xyz);
    }
    if (mode == 3u || mode == 4u) {
        uint r = mode - 3u;
        float s = (r == 1u) ? v : u;
        float t = (r == 1u) ? (1.0f - u) : v;
        float3 a = fpCoreEvalEdgeExact(edgeTables, fpCoreCellEdge(cellDefs, ci, r), s);
        float3 b = fpCoreEvalEdgeExact(edgeTables, fpCoreCellEdge(cellDefs, ci, r + 2u), 1.0f - s);
        return fpEvalRevolutionSpan(a, b, cellPackets[base + 1u].xyz, hdr.z, hdr.w,
                                    fpCoreArcToBez(edgeTables, fpCoreCellEdge(cellDefs, ci, r + 1u), t));
    }
    if (mode == 5u) {
        float3 a[4], b[4];
        fpCoreLoadEdgePts(edgeTables, fpCoreCellEdge(cellDefs, ci, 0u), a);
        fpCoreLoadEdgePts(edgeTables, fpCoreCellEdge(cellDefs, ci, 2u), b);
        float3 bottom = fpCoreEvalEdgeExact(edgeTables, fpCoreCellEdge(cellDefs, ci, 0u), u);
        float3 top    = fpCoreEvalEdgeExact(edgeTables, fpCoreCellEdge(cellDefs, ci, 2u), 1.0f - u);
        float3 left   = fpCoreEvalEdgeExact(edgeTables, fpCoreCellEdge(cellDefs, ci, 3u), 1.0f - v);
        float3 right  = fpCoreEvalEdgeExact(edgeTables, fpCoreCellEdge(cellDefs, ci, 1u), v);
        return fpEvalCoonsQuad(a[0], a[3], b[3], b[0], bottom, top, left, right, u, v);
    }
    if (mode == 2u) {
        uint rb   = uint(hdr.z + 0.5f);
        float w1  = cellPackets[base + 1u].x;
        float w2  = cellPackets[base + 1u].y;
        float sArc = (rb == 1u) ? v : u;
        float yArc = (rb == 1u) ? (1.0f - u) : v;
        uint packA = fpCoreCellEdge(cellDefs, ci, rb);
        uint packB = fpCoreCellEdge(cellDefs, ci, rb + 2u);
        float3 eA[4], eB[4];
        fpCoreLoadEdgePts(edgeTables, packA, eA);
        fpCoreLoadEdgePts(edgeTables, packB, eB);
        float3 A = fpBezEval(eA[0], eA[1], eA[2], eA[3], fpCoreArcToBez(edgeTables, packA, sArc));
        float3 B = fpBezEval(eB[0], eB[1], eB[2], eB[3], fpCoreArcToBez(edgeTables, packB, 1.0f - sArc));
        float ym = 1.0f - yArc;
        float sc = 3.0f * ym * ym * yArc * w1 + 3.0f * ym * yArc * yArc * w2 + yArc * yArc * yArc;
        return A + (B - A) * sc;
    }
    float3 rDir[2];
    for (uint di = 0u; di < 2u; ++di) {
        bool isU = (di == 1u);
        rDir[di] = fpCoreEvalQuadRibbonDir(edgeTables, cellDefs, cellPackets, ci, base,
                                           isU ? 3u : 0u, isU ? 1u : 2u, isU,
                                           isU ? v : u, isU ? u : v);
    }
    float du = hdr.z * u * (1.0f - u);
    float dv = hdr.w * v * (1.0f - v);
    float wv = (du * du) / max(du * du + dv * dv, 1e-24f);
    return rDir[1] + (rDir[0] - rDir[1]) * wv;
}

inline float3 fpCoreEvalTriRibbon(StructuredBuffer<float4> edgeTables,
                                  StructuredBuffer<uint4> cellDefs,
                                  StructuredBuffer<float4> cellPackets,
                                  uint ci, uint base, uint k, float sArc, float h, bool useWarp) {
    uint pack = fpCoreCellEdge(cellDefs, ci, k);
    float s = fpCoreArcToBez(edgeTables, pack, sArc);
    float3 e[4];
    fpCoreLoadEdgePts(edgeTables, pack, e);
    float3 A = fpBezEval(e[0], e[1], e[2], e[3], s);
    uint sb = base + 1u + k * 6u;
    float3 oppV = cellPackets[sb + 5u].xyz;
    float3 chord = oppV - A;
    FpCrossSample c = fpCoreEvalCross(edgeTables, pack, cellPackets[sb + 0u], cellPackets[sb + 1u], cellPackets[sb + 2u], s);
    float tau = lerp(cellPackets[sb + 2u].w, cellPackets[sb + 3u].w, c.f);
    float mA  = tau * fpIdealSpeed(chord, c.d);
    float3 arr0 = cellPackets[sb + 3u].xyz;
    float3 arr1 = cellPackets[sb + 4u].xyz;
    float3 oppMid = oppV - fpBezEval(e[0], e[1], e[2], e[3], 0.5f);
    float3 arrDir = fpSlerpDir(arr0, arr1, c.f, oppMid);
    float atau = lerp(cellPackets[sb + 4u].w, cellPackets[sb + 5u].w, c.f);
    float mB   = atau * fpIdealSpeed(-chord, -arrDir);
    float hw   = useWarp ? (h + s * (1.0f - s) * h * (1.0f - h)) : h;
    return fpHermiteEval(A, oppV, c.d * mA, arrDir * mB, hw);
}

inline float3 fpCoreEvalTriPos(StructuredBuffer<float4> edgeTables,
                               StructuredBuffer<uint4> cellDefs,
                               StructuredBuffer<float4> cellPackets,
                               uint ci, uint base, float w1, float w2,
                               bool useCanonicalBoundary) {
    float b[3] = { max(0.0f, 1.0f - w1 - w2), max(0.0f, w1), max(0.0f, w2) };
    if (b[2] <= 1e-6f || b[0] <= 1e-6f || b[1] <= 1e-6f) {
        uint side = (b[2] <= 1e-6f) ? 0u : ((b[0] <= 1e-6f) ? 1u : 2u);
        float bA = b[side], bB = b[(side + 1u) % 3u];
        uint pack = fpCoreCellEdge(cellDefs, ci, side);
        float sArc = bB / max(bA + bB, 1e-12f);
        return useCanonicalBoundary
            ? fpCoreEvalEdgeCanonicalArc(edgeTables, pack, sArc)
            : fpCoreEvalEdgeExact(edgeTables, pack, sArc);
    }
    float4 hdr = cellPackets[base + 0u];
    int apexIdx = int(round(hdr.y));
    float apexBlend = hdr.z;
    bool pureApex = (apexIdx >= 0) && (apexBlend >= 1.0f - 1e-5f);
    bool hasApex  = (apexIdx >= 0) && (apexBlend > 1e-5f);
    uint nIter    = pureApex ? 1u : (hasApex ? 4u : 3u);
    float3 refP = float3(0.0f, 0.0f, 0.0f);
    bool hasRef = false;
    float3 acc  = float3(0.0f, 0.0f, 0.0f);
    float sumW  = 0.0f;
    float3 rApex = float3(0.0f, 0.0f, 0.0f);
    for (uint it = 0u; it < nIter; ++it) {
        bool isApexStep = pureApex || (it == 3u);
        uint k = isApexStep ? ((uint(max(apexIdx, 0)) + 1u) % 3u) : it;
        float bA = b[k], bB = b[(k + 1u) % 3u], bH = b[(k + 2u) % 3u];
        float3 r = fpCoreEvalTriRibbon(edgeTables, cellDefs, cellPackets, ci, base, k, bB / max(bA + bB, 1e-12f), bH, !isApexStep);
        if (isApexStep) {
            rApex = r;
        } else {
            if (!hasRef) { refP = r; hasRef = true; }
            float w = (bA * bB) * (bA * bB);
            acc += (r - refP) * w;
            sumW += w;
        }
    }
    if (pureApex) return rApex;
    float3 outP = refP + acc / max(sumW, 1e-24f);
    if (hasApex) outP = outP + (rApex - outP) * apexBlend;
    return outP;
}

inline float3 fpCoreEvalDigonPos(StructuredBuffer<float4> edgeTables,
                                 StructuredBuffer<uint4> cellDefs,
                                 StructuredBuffer<float4> cellPackets,
                                 uint ci, uint base, float u, float v,
                                 bool useCanonicalBoundary) {
    uint pack0 = fpCoreCellEdge(cellDefs, ci, 0u);
    uint pack1 = fpCoreCellEdge(cellDefs, ci, 1u);
    if (useCanonicalBoundary) {
        if (u <= 1e-6f) return fpCoreEvalEdgeCanonicalArc(edgeTables, pack0, 0.0f);
        if (u >= 1.0f - 1e-6f) return fpCoreEvalEdgeCanonicalArc(edgeTables, pack0, 1.0f);
        if (v <= 1e-6f) return fpCoreEvalEdgeCanonicalArc(edgeTables, pack0, u);
        if (v >= 1.0f - 1e-6f) return fpCoreEvalEdgeCanonicalArc(edgeTables, pack1, 1.0f - u);
    }
    float3 e0[4], e1[4];
    fpCoreLoadEdgePts(edgeTables, pack0, e0);
    if (!useCanonicalBoundary) {
        if (u <= 1e-6f) return e0[0];
        if (u >= 1.0f - 1e-6f) return e0[3];
    }
    float t0 = fpCoreArcToBez(edgeTables, pack0, u);
    float3 A = fpBezEval(e0[0], e0[1], e0[2], e0[3], t0);
    if (!useCanonicalBoundary && v <= 1e-6f) return A;
    fpCoreLoadEdgePts(edgeTables, pack1, e1);
    float t1 = fpCoreArcToBez(edgeTables, pack1, 1.0f - u);
    float3 B = fpBezEval(e1[0], e1[1], e1[2], e1[3], t1);
    if (!useCanonicalBoundary && v >= 1.0f - 1e-6f) return B;
    float3 chord = B - A;
    float3 dirs[2];
    for (uint side = 0u; side < 2u; ++side) {
        uint pk  = (side == 1u) ? pack1 : pack0;
        float ts = (side == 1u) ? t1 : t0;
        uint sb  = base + 1u + side * 4u;
        FpCrossSample c = fpCoreEvalCross(edgeTables, pk, cellPackets[sb], cellPackets[sb + 1u], cellPackets[sb + 2u], ts);
        float3 ch = (side == 1u) ? -chord : chord;
        float cT = dot(ch, c.T);
        float cR = max(0.0f, dot(ch, c.R));
        float mL = sqrt(cT * cT + cR * cR);
        dirs[side] = (mL > 1e-6f) ? (c.T * (cT / mL) + c.R * (cR / mL)) : c.R;
    }
    float spd0 = fpIdealSpeed(chord, dirs[0]);
    float spd1 = fpIdealSpeed(-chord, dirs[1]);
    return fpHermiteEval(A, B, dirs[0] * spd0, -dirs[1] * spd1, v);
}

inline float3 fpCoreEvalPentPos(StructuredBuffer<float4> edgeTables,
                                StructuredBuffer<uint4> cellDefs,
                                StructuredBuffer<float4> cellPackets,
                                uint ci, uint base, float x, float y,
                                bool useCanonicalBoundary) {
    float d[5];
    float minD = 1e9f;
    uint minK = 0u;
    for (uint i = 0u; i < 5u; ++i) {
        uint j = (i + 1u) % 5u;
        float ax = FP_PENT_VX[i], ay = FP_PENT_VY[i], bx = FP_PENT_VX[j], by = FP_PENT_VY[j];
        d[i] = abs(((ay - by) * x + (bx - ax) * y + (ax * by - bx * ay)) * FP_PENT_SCALE);
        if (d[i] < minD) { minD = d[i]; minK = i; }
    }
    if (minD < 1e-5f) {
        float dp = d[(minK + 4u) % 5u];
        float dn = d[(minK + 1u) % 5u];
        uint pack = fpCoreCellEdge(cellDefs, ci, minK);
        float sArc = dp / max(dp + dn, 1e-12f);
        return useCanonicalBoundary
            ? fpCoreEvalEdgeCanonicalArc(edgeTables, pack, sArc)
            : fpCoreEvalEdgeExact(edgeTables, pack, sArc);
    }
    float3 refP = float3(0.0f, 0.0f, 0.0f);
    float sumW = 0.0f;
    float3 acc = float3(0.0f, 0.0f, 0.0f);
    uint kLim = cellDefs[ci * 2u].x;
    for (uint k = 0u; k < kLim; ++k) {
        float w = 1.0f;
        for (uint j = 0u; j < 5u; ++j) if (j != k) w *= d[j] * d[j];
        uint prev = (k + 4u) % 5u, next = (k + 1u) % 5u;
        uint opp0Idx = (k + 3u) % 5u, opp1Idx = (k + 2u) % 5u;
        float u = d[prev] / max(d[prev] + d[next], 1e-12f);
        float d2 = d[opp1Idx], d3 = d[opp0Idx];
        float h = d[k] / max(d[k] + FP_PENT_ALPHAH * (d2 * d3) / max(d2 + d3, 1e-12f), 1e-12f);
        uint pack = fpCoreCellEdge(cellDefs, ci, k);
        float s = fpCoreArcToBez(edgeTables, pack, u);
        float3 eCur[4], opp0[4], opp1[4], ePrev[4], eNext[4];
        fpCoreLoadEdgePts(edgeTables, pack, eCur);
        float3 A = fpBezEval(eCur[0], eCur[1], eCur[2], eCur[3], s);
        fpCoreLoadEdgePts(edgeTables, fpCoreCellEdge(cellDefs, ci, opp0Idx), opp0);
        fpCoreLoadEdgePts(edgeTables, fpCoreCellEdge(cellDefs, ci, opp1Idx), opp1);
        float3 B = fpLagrange5(
            opp0[3],
            fpBezEval(opp0[0], opp0[1], opp0[2], opp0[3], 0.5f),
            opp0[0],
            fpBezEval(opp1[0], opp1[1], opp1[2], opp1[3], 0.5f),
            opp1[0],
            u);
        float3 chord = B - A;
        uint sb = base + 1u + k * 6u;
        FpCrossSample c = fpCoreEvalCross(edgeTables, pack, cellPackets[sb + 0u], cellPackets[sb + 1u], cellPackets[sb + 2u], s);
        float tau = lerp(cellPackets[sb + 2u].w, cellPackets[sb + 3u].w, c.f);
        float mA  = tau * fpIdealSpeed(chord, c.d);
        fpCoreLoadEdgePts(edgeTables, fpCoreCellEdge(cellDefs, ci, prev), ePrev);
        fpCoreLoadEdgePts(edgeTables, fpCoreCellEdge(cellDefs, ci, next), eNext);
        float3 D0 = -fpBezTangent(ePrev[0], ePrev[1], ePrev[2], ePrev[3], 0.0f);
        float3 D4 =  fpBezTangent(eNext[0], eNext[1], eNext[2], eNext[3], 1.0f);
        float3 D1 = cellPackets[sb + 3u].xyz;
        float3 D2 = cellPackets[sb + 4u].xyz;
        float3 D3 = cellPackets[sb + 5u].xyz;
        float3 arrDir = fpSafeUnit(fpLagrange5(D0, D1, D2, D3, D4, c.f));
        float atau = lerp(cellPackets[sb + 4u].w, cellPackets[sb + 5u].w, c.f);
        float mB   = atau * fpIdealSpeed(-chord, -arrDir);
        float3 rP  = fpHermiteEval(A, B, c.d * mA, arrDir * mB, h);
        if (k == 0u) refP = rP;
        acc += (rP - refP) * w;
        sumW += w;
    }
    return refP + acc / max(sumW, 1e-24f);
}

inline float3 fpCoreEvalCellPos(StructuredBuffer<float4> edgeTables,
                                StructuredBuffer<uint4> cellDefs,
                                StructuredBuffer<float4> cellPackets,
                                uint sides, uint ci, uint base, float u, float v,
                                bool useCanonicalBoundary) {
    if (sides == 4u) return fpCoreEvalQuadPos(edgeTables, cellDefs, cellPackets, ci, base, u, v);
    if (sides == 3u) return fpCoreEvalTriPos(edgeTables, cellDefs, cellPackets, ci, base, u, v, useCanonicalBoundary);
    if (sides == 5u) return fpCoreEvalPentPos(edgeTables, cellDefs, cellPackets, ci, base, u, v, useCanonicalBoundary);
    return fpCoreEvalDigonPos(edgeTables, cellDefs, cellPackets, ci, base, u, v, useCanonicalBoundary);
}

inline float3 fpCoreEvalCadAliasPos(StructuredBuffer<float4> edgeTables,
                                    StructuredBuffer<uint4> cellDefs,
                                    StructuredBuffer<float4> cellPackets,
                                    StructuredBuffer<uint4> aliasTasks,
                                    uint aliasCount,
                                    uint ci,
                                    uint4 task) {
    float u = asfloat(task.z);
    float v = asfloat(task.w);
    uint4 def0 = cellDefs[ci * 2u];
    uint sides = def0.x;
    uint base  = ci * FP_CELL_STRIDE;
    if (sides == 6u) {
        return fpCoreEvalEdgeExact(edgeTables, task.w, u);
    }
    float2 uv = fpCoreGradePatchGrid(edgeTables, aliasTasks, cellDefs, aliasCount, ci, def0, u, v);
    return fpCoreEvalCellPos(edgeTables, cellDefs, cellPackets, sides, ci, base, uv.x, uv.y, false);
}

inline FpSurfSample fpCoreEvalCadAliasWithNormal(StructuredBuffer<float4> edgeTables,
                                                 StructuredBuffer<uint4> cellDefs,
                                                 StructuredBuffer<float4> cellPackets,
                                                 StructuredBuffer<uint4> aliasTasks,
                                                 uint aliasCount,
                                                 uint ci,
                                                 uint4 task) {
    float u = asfloat(task.z);
    float v = asfloat(task.w);
    uint4 def0 = cellDefs[ci * 2u];
    uint sides = def0.x;
    uint base  = ci * FP_CELL_STRIDE;

    FpSurfSample outS;
    outS.pos  = float3(0.0f, 0.0f, 0.0f);
    outS.norm = float3(0.0f, 1.0f, 0.0f);

    if (sides == 6u) {
        outS.norm = cellPackets[base + 0u].xyz;
        outS.pos  = fpCoreEvalEdgeCanonicalArc(edgeTables, task.w, u);
        return outS;
    }

    float2 graded = fpCoreGradePatchGrid(edgeTables, aliasTasks, cellDefs, aliasCount, ci, def0, u, v);
    u = graded.x;
    v = graded.y;
    float4 hdr     = cellPackets[base + 0u];
    float flipSign = hdr.x;
    bool needFD    = false;
    float hu = 2e-3f, hv = 2e-3f;
    bool useCross  = false;
    uint cPack = 0u, cSb = 0u;
    float cArc = 0.0f;
    float3 analyticN = float3(0.0f, 0.0f, 0.0f);

    if (sides == 4u) {
        uint mode = uint(hdr.y + 0.5f);
        if (mode == 1u) {
            uint pack0 = fpCoreCellEdge(cellDefs, ci, 0u);
            uint pack1 = fpCoreCellEdge(cellDefs, ci, 1u);
            float3 e0[4], e1[4];
            fpCoreLoadEdgePts(edgeTables, pack0, e0);
            fpCoreLoadEdgePts(edgeTables, pack1, e1);
            analyticN = cross(fpBezTangent(e0[0], e0[1], e0[2], e0[3], fpCoreArcToBez(edgeTables, pack0, u)),
                              fpBezTangent(e1[0], e1[1], e1[2], e1[3], fpCoreArcToBez(edgeTables, pack1, v)));
        } else if (mode == 2u) {
            uint rb   = uint(hdr.z + 0.5f);
            float w1  = cellPackets[base + 1u].x;
            float w2  = cellPackets[base + 1u].y;
            float sArc = (rb == 1u) ? v : u;
            float yArc = (rb == 1u) ? (1.0f - u) : v;
            uint packA = fpCoreCellEdge(cellDefs, ci, rb);
            uint packB = fpCoreCellEdge(cellDefs, ci, rb + 2u);
            float3 eA[4], eB[4];
            fpCoreLoadEdgePts(edgeTables, packA, eA);
            fpCoreLoadEdgePts(edgeTables, packB, eB);
            float tA = fpCoreArcToBez(edgeTables, packA, sArc);
            float tB = fpCoreArcToBez(edgeTables, packB, 1.0f - sArc);
            float3 A  = fpBezEval(eA[0], eA[1], eA[2], eA[3], tA);
            float3 B  = fpBezEval(eB[0], eB[1], eB[2], eB[3], tB);
            float3 dA =  fpBezTangent(eA[0], eA[1], eA[2], eA[3], tA) * fpCoreEdgeLen(edgeTables, packA);
            float3 dB = -fpBezTangent(eB[0], eB[1], eB[2], eB[3], tB) * fpCoreEdgeLen(edgeTables, packB);
            float ym  = 1.0f - yArc;
            float sc  = 3.0f * ym * ym * yArc * w1 + 3.0f * ym * yArc * yArc * w2 + yArc * yArc * yArc;
            float3 ds = lerp(dA, dB, sc);
            float3 dy = B - A;
            analyticN = (rb == 1u) ? cross(dy, -ds) : cross(ds, dy);
        } else if (mode >= 3u) {
            needFD = true;
        } else if (v <= 1e-5f)       { useCross = true; cPack = fpCoreCellEdge(cellDefs, ci, 0u); cSb = base + 1u;  cArc = u; }
        else if (u >= 1.0f - 1e-5f)  { useCross = true; cPack = fpCoreCellEdge(cellDefs, ci, 1u); cSb = base + 5u;  cArc = v; }
        else if (v >= 1.0f - 1e-5f)  { useCross = true; cPack = fpCoreCellEdge(cellDefs, ci, 2u); cSb = base + 9u;  cArc = 1.0f - u; }
        else if (u <= 1e-5f)         { useCross = true; cPack = fpCoreCellEdge(cellDefs, ci, 3u); cSb = base + 13u; cArc = 1.0f - v; }
        else { needFD = true; hu = min(2e-3f, 0.25f * min(u, 1.0f - u)); hv = min(2e-3f, 0.25f * min(v, 1.0f - v)); }
    } else if (sides == 3u) {
        float b0 = max(0.0f, 1.0f - u - v), b1 = max(0.0f, u), b2 = max(0.0f, v);
        if (b2 <= 1e-5f)      { useCross = true; cPack = fpCoreCellEdge(cellDefs, ci, 0u); cSb = base + 1u;  cArc = b1 / max(b0 + b1, 1e-12f); }
        else if (b0 <= 1e-5f) { useCross = true; cPack = fpCoreCellEdge(cellDefs, ci, 1u); cSb = base + 7u;  cArc = b2 / max(b1 + b2, 1e-12f); }
        else if (b1 <= 1e-5f) { useCross = true; cPack = fpCoreCellEdge(cellDefs, ci, 2u); cSb = base + 13u; cArc = b0 / max(b2 + b0, 1e-12f); }
        else { needFD = true; float h = min(2e-3f, 0.25f * min(b0, min(b1, b2))); hu = h; hv = h; }
    } else if (sides == 2u) {
        uint pack0 = fpCoreCellEdge(cellDefs, ci, 0u);
        uint pack1 = fpCoreCellEdge(cellDefs, ci, 1u);
        if (u <= 1e-5f || u >= 1.0f - 1e-5f) {
            bool atEnd = u >= 1.0f - 1e-5f;
            float3 e0[4], e1[4];
            fpCoreLoadEdgePts(edgeTables, pack0, e0);
            fpCoreLoadEdgePts(edgeTables, pack1, e1);
            analyticN = atEnd
                ? cross(fpBezTangent(e0[0], e0[1], e0[2], e0[3], 1.0f),  fpBezTangent(e1[0], e1[1], e1[2], e1[3], 0.0f))
                : cross(fpBezTangent(e0[0], e0[1], e0[2], e0[3], 0.0f), -fpBezTangent(e1[0], e1[1], e1[2], e1[3], 1.0f));
            if (dot(analyticN, analyticN) < 1e-10f) { useCross = true; cPack = pack0; cSb = base + 1u; cArc = atEnd ? 1.0f : 0.0f; }
        } else if (v <= 1e-5f)      { useCross = true; cPack = pack0; cSb = base + 1u; cArc = u; }
        else if (v >= 1.0f - 1e-5f) { useCross = true; cPack = pack1; cSb = base + 5u; cArc = 1.0f - u; }
        else { needFD = true; hu = min(2e-3f, 0.25f * min(u, 1.0f - u)); hv = min(2e-3f, 0.25f * min(v, 1.0f - v)); }
    } else {
        float d[5];
        float minD = 1e9f;
        uint minK = 0u;
        for (uint k = 0u; k < 5u; ++k) {
            uint j = (k + 1u) % 5u;
            float ax = FP_PENT_VX[k], ay = FP_PENT_VY[k], bx = FP_PENT_VX[j], by = FP_PENT_VY[j];
            d[k] = abs(((ay - by) * u + (bx - ax) * v + (ax * by - bx * ay)) * FP_PENT_SCALE);
            if (d[k] < minD) { minD = d[k]; minK = k; }
        }
        if (minD <= 1e-4f) {
            float dp = d[(minK + 4u) % 5u], dn = d[(minK + 1u) % 5u];
            useCross = true;
            cPack = fpCoreCellEdge(cellDefs, ci, minK);
            cSb = base + 1u + minK * 6u;
            cArc = dp / max(dp + dn, 1e-12f);
        } else {
            needFD = true;
            float h = min(2e-3f, 0.25f * minD);
            hu = h;
            hv = h;
        }
    }

    uint nPts = needFD ? 5u : 1u;
    const float ox[5] = { 0.0f, hu, -hu, 0.0f, 0.0f };
    const float oy[5] = { 0.0f, 0.0f, 0.0f, hv, -hv };
    float3 pts[5];
    for (uint si = 0u; si < nPts; ++si) {
        pts[si] = fpCoreEvalCellPos(edgeTables, cellDefs, cellPackets, sides, ci, base, u + ox[si], v + oy[si], true);
    }
    outS.pos = pts[0];
    float3 rawN = analyticN;
    if (useCross) {
        FpCrossSample c = fpCoreEvalCross(edgeTables, cPack, cellPackets[cSb], cellPackets[cSb + 1u], cellPackets[cSb + 2u],
                                          fpCoreArcToBez(edgeTables, cPack, cArc));
        rawN = cross(c.T, c.R);
    } else if (needFD) {
        rawN = cross(pts[1] - pts[2], pts[3] - pts[4]);
    }
    outS.norm = fpSafeNorm(rawN) * flipSign;
    return outS;
}

// =============================================================================
// Single-Pass Organic SplinePatch Evaluation (Chiyokura-Kimura Gregory)
// =============================================================================

inline FpCubic fpCoreLoadCageEdgeCubicOrg(StructuredBuffer<float4> cageVerts,
                                          StructuredBuffer<float4> cageEdges,
                                          uint packed) {
    uint ei = packed >> 1u;
    bool rev = (packed & 1u) != 0u;
    float4 e0 = cageEdges[ei * 2u];
    float4 e1 = cageEdges[ei * 2u + 1u];
    float3 p0 = cageVerts[asuint(e0.w)].xyz;
    float3 p3 = cageVerts[asuint(e1.w)].xyz;
    float3 ha = e0.xyz;
    float3 hb = e1.xyz;
    float ch = length(p3 - p0);
    bool straight = (ch > 1e-12f && length(ha) <= 1e-6f * ch && length(hb) <= 1e-6f * ch);
    float3 p1 = straight ? lerp(p0, p3, 1.0f / 3.0f) : (p0 + ha);
    float3 p2 = straight ? lerp(p0, p3, 2.0f / 3.0f) : (p3 + hb);
    FpCubic c;
    if (rev) {
        c.p0 = p3; c.p1 = p2; c.p2 = p1; c.p3 = p0;
    } else {
        c.p0 = p0; c.p1 = p1; c.p2 = p2; c.p3 = p3;
    }
    return c;
}

inline float3 fpCoreOrgGridStart(StructuredBuffer<float4> cageVerts,
                                 StructuredBuffer<float4> cageEdges,
                                 uint pack) {
    FpCubic e = fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, pack);
    return fpSafeNorm(e.p1 - e.p0);
}

inline float fpCoreOrgBezierT(StructuredBuffer<float4> cageEdges,
                              uint edgeCount,
                              uint pack,
                              float fraction) {
    if (fraction <= 0.0f || fraction >= 1.0f) return clamp(fraction, 0.0f, 1.0f);
    uint base = edgeCount * 2u + (pack >> 1u) * 4u;
    return fpSampleOrgDensity(cageEdges[base + 0u], cageEdges[base + 1u],
                              cageEdges[base + 2u], cageEdges[base + 3u],
                              fraction, (pack & 1u) != 0u);
}

inline float2 fpCoreOrgGridTriangle(StructuredBuffer<float4> cageVerts,
                                    StructuredBuffer<float4> cageEdges,
                                    uint edgeCount,
                                    uint3 edges,
                                    float u,
                                    float v) {
    float3 b = float3(1.0f - u - v, u, v);
    float3 mid = float3(fpCoreOrgBezierT(cageEdges, edgeCount, edges.x, 0.5f),
                        fpCoreOrgBezierT(cageEdges, edgeCount, edges.y, 0.5f),
                        fpCoreOrgBezierT(cageEdges, edgeCount, edges.z, 0.5f));
    FpTriCorner corner = fpGridTriCorner(mid);
    float3 result = b;
    if (corner.strength < 1.0f) {
        float3 q = fpGridTriSymQ(b);
        float3 f = float3(fpCoreOrgBezierT(cageEdges, edgeCount, edges.x, q.x),
                          fpCoreOrgBezierT(cageEdges, edgeCount, edges.y, q.y),
                          fpCoreOrgBezierT(cageEdges, edgeCount, edges.z, q.z));
        result = fpGridTriSymBlend(b, q, f);
    }
    if (corner.strength > 0.0f) {
        float r = b[corner.left] + b[corner.right];
        float q = fpCoreOrgBezierT(cageEdges, edgeCount, edges[corner.left], b[corner.right] / max(r, 1e-8f));
        float fK = fpCoreOrgBezierT(cageEdges, edgeCount, edges[corner.k], r);
        float fR = fpCoreOrgBezierT(cageEdges, edgeCount, edges[corner.right], 1.0f - r);
        float3 row = fpGridTriRailRow(corner.k, q, fK, fR,
                                      fpCoreOrgGridStart(cageVerts, cageEdges, edges[corner.k]),
                                      fpCoreOrgGridStart(cageVerts, cageEdges, edges[corner.right] ^ 1u));
        result = lerp(result, row, corner.strength);
    }
    return result.yz;
}

inline float3 fpCoreEvalOrgEdgeExact(StructuredBuffer<float4> cageVerts,
                                     StructuredBuffer<float4> cageEdges,
                                     uint pack,
                                     float s) {
    FpCubic e = fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, pack);
    if (s <= 1e-6f) return e.p0;
    if (s >= 1.0f - 1e-6f) return e.p3;
    return fpBezEval(e.p0, e.p1, e.p2, e.p3, s);
}

inline FpOrgQuadRaw fpCoreEvalOrgQuadRaw(StructuredBuffer<float4> cageVerts,
                                         StructuredBuffer<float4> cageEdges,
                                         StructuredBuffer<uint4> cellDefs,
                                         uint ci, float uIn, float vIn) {
    uint e0p = fpCoreCellEdge(cellDefs, ci, 0u);
    uint e1p = fpCoreCellEdge(cellDefs, ci, 1u);
    uint e2p = fpCoreCellEdge(cellDefs, ci, 2u);
    uint e3p = fpCoreCellEdge(cellDefs, ci, 3u);
    FpCubic raw0 = fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, e0p);
    FpCubic raw1 = fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, e1p);
    FpCubic raw2 = fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, e2p);
    FpCubic raw3 = fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, e3p);
    float3 refP = raw0.p0;
    FpCubic c0 = fpOrgShiftEdge(raw0, refP);
    FpCubic c1 = fpOrgShiftEdge(raw1, refP);
    FpCubic c2 = fpOrgShiftEdge(raw2, refP);
    FpCubic c3 = fpOrgShiftEdge(raw3, refP);

    float u = clamp(uIn, 0.0f, 1.0f);
    float v = clamp(vIn, 0.0f, 1.0f);
    FpOrgQuadCore core = fpEvalOrgQuadCore(c0, c1, c2, c3, u, v);
    float3 pos = refP + core.pos;
    if (v <= 1e-6f)             pos = fpCoreEvalOrgEdgeExact(cageVerts, cageEdges, e0p, u);
    else if (u >= 1.0f - 1e-6f) pos = fpCoreEvalOrgEdgeExact(cageVerts, cageEdges, e1p, v);
    else if (v >= 1.0f - 1e-6f) pos = fpCoreEvalOrgEdgeExact(cageVerts, cageEdges, e2p, 1.0f - u);
    else if (u <= 1e-6f)        pos = fpCoreEvalOrgEdgeExact(cageVerts, cageEdges, e3p, 1.0f - v);

    FpOrgQuadRaw r;
    r.pos = pos;
    r.n   = cross(core.du, core.dv);
    r.s   = length(core.du) * length(core.dv);
    return r;
}

inline FpSurfSample fpCoreEvalOrgQuad(StructuredBuffer<float4> cageVerts,
                                      StructuredBuffer<float4> cageEdges,
                                      StructuredBuffer<uint4> cellDefs,
                                      uint ci, float uIn, float vIn) {
    float u = clamp(uIn, 0.0f, 1.0f);
    float v = clamp(vIn, 0.0f, 1.0f);
    FpOrgQuadRaw r = fpCoreEvalOrgQuadRaw(cageVerts, cageEdges, cellDefs, ci, u, v);
    float3 n = r.n;
    if (length(n) <= 0.02f * r.s) {
        // Tangent-continuous corner: both side tangents are parallel, so take limit just inside cell.
        FpOrgQuadRaw q = fpCoreEvalOrgQuadRaw(cageVerts, cageEdges, cellDefs, ci, lerp(u, 0.5f, 0.02f), lerp(v, 0.5f, 0.02f));
        n = q.n;
        if (length(n) <= 0.02f * q.s) {
            n = fpCoreEvalOrgQuadRaw(cageVerts, cageEdges, cellDefs, ci, lerp(u, 0.5f, 0.1f), lerp(v, 0.5f, 0.1f)).n;
        }
    }
    FpSurfSample res;
    res.pos  = r.pos;
    res.norm = fpSafeNorm(n);
    return res;
}

inline FpSurfSample fpCoreEvalOrgTri(StructuredBuffer<float4> cageVerts,
                                     StructuredBuffer<float4> cageEdges,
                                     StructuredBuffer<uint4> cellDefs,
                                     uint ci, float w1In, float w2In) {
    uint e0p = fpCoreCellEdge(cellDefs, ci, 0u);
    uint e1p = fpCoreCellEdge(cellDefs, ci, 1u);
    uint e2p = fpCoreCellEdge(cellDefs, ci, 2u);
    FpCubic raw0 = fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, e0p);
    FpCubic raw1 = fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, e1p);
    FpCubic raw2 = fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, e2p);
    float3 refP = raw0.p0;
    FpCubic c0 = fpOrgShiftEdge(raw0, refP);
    FpCubic c1 = fpOrgShiftEdge(raw1, refP);
    FpCubic c2 = fpOrgShiftEdge(raw2, refP);
    FpOrgEdgeCD cd0 = fpOrgEdgeCD(c2, c0, c1);
    FpOrgEdgeCD cd1 = fpOrgEdgeCD(c0, c1, c2);
    FpOrgEdgeCD cd2 = fpOrgEdgeCD(c1, c2, c0);

    float w1 = max(0.0f, w1In), w2 = max(0.0f, w2In), w0 = max(0.0f, 1.0f - w1 - w2);
    float3 pos = refP + fpEvalOrgTriPosRaw(c0, c1, c2, cd0, cd1, cd2, w1, w2);
    if (w2 <= 1e-6f)      pos = fpCoreEvalOrgEdgeExact(cageVerts, cageEdges, e0p, w1 / max(w0 + w1, 1e-12f));
    else if (w0 <= 1e-6f) pos = fpCoreEvalOrgEdgeExact(cageVerts, cageEdges, e1p, w2 / max(w1 + w2, 1e-12f));
    else if (w1 <= 1e-6f) pos = fpCoreEvalOrgEdgeExact(cageVerts, cageEdges, e2p, w0 / max(w2 + w0, 1e-12f));

    float3 n = float3(0.0f, 0.0f, 0.0f);
    if (w2 <= 1e-5f) {
        float3 tU = fpBezDeriv(c0.p0, c0.p1, c0.p2, c1.p0, w1);
        float3 tV = fpBezEval(fpOrgLoadB0(c2, c0), cd0.d0, cd0.d1, fpOrgLoadB3(c0, c1), w1) * 3.0f;
        n = cross(tU, tV);
    } else if (w0 <= 1e-5f) {
        float3 tU = fpBezDeriv(c1.p0, c1.p1, c1.p2, c2.p0, w2);
        float3 tV = fpBezEval(fpOrgLoadB0(c0, c1), cd1.d0, cd1.d1, fpOrgLoadB3(c1, c2), w2) * 3.0f;
        n = cross(tU, tV);
    } else if (w1 <= 1e-5f) {
        float3 tU = fpBezDeriv(c2.p0, c2.p1, c2.p2, c0.p0, w0);
        float3 tV = fpBezEval(fpOrgLoadB0(c1, c2), cd2.d0, cd2.d1, fpOrgLoadB3(c2, c0), w0) * 3.0f;
        n = cross(tU, tV);
    } else {
        float h = min(1e-3f, 0.25f * min(w0, min(w1, w2)));
        float3 du = fpEvalOrgTriPosRaw(c0, c1, c2, cd0, cd1, cd2, w1 + h, w2)
                  - fpEvalOrgTriPosRaw(c0, c1, c2, cd0, cd1, cd2, w1 - h, w2);
        float3 dv = fpEvalOrgTriPosRaw(c0, c1, c2, cd0, cd1, cd2, w1, w2 + h)
                  - fpEvalOrgTriPosRaw(c0, c1, c2, cd0, cd1, cd2, w1, w2 - h);
        n = cross(du, dv);
    }

    FpSurfSample res;
    res.pos  = pos;
    res.norm = fpSafeNorm(n);
    return res;
}

inline FpSurfSample fpCoreEvalOrgDigon(StructuredBuffer<float4> cageVerts,
                                       StructuredBuffer<float4> cageEdges,
                                       StructuredBuffer<uint4> cellDefs,
                                       uint ci, float uIn, float vIn) {
    uint pack0 = fpCoreCellEdge(cellDefs, ci, 0u);
    uint pack1 = fpCoreCellEdge(cellDefs, ci, 1u);
    FpCubic e0 = fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, pack0);
    FpCubic e1 = fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, pack1);
    float u = clamp(uIn, 0.0f, 1.0f), v = clamp(vIn, 0.0f, 1.0f);
    float3 A = fpBezEval(e0.p0, e0.p1, e0.p2, e0.p3, u);
    float3 B = fpBezEval(e1.p0, e1.p1, e1.p2, e1.p3, 1.0f - u);
    float3 pos = A + (B - A) * v;
    if (u <= 1e-6f)             pos = e0.p0;
    else if (u >= 1.0f - 1e-6f) pos = e0.p3;
    else if (v <= 1e-6f)        pos = A;
    else if (v >= 1.0f - 1e-6f) pos = B;

    float3 rawN = float3(0.0f, 0.0f, 0.0f);
    if (u <= 1e-5f) {
        rawN = cross(fpBezTangent(e0.p0, e0.p1, e0.p2, e0.p3, 0.0f), -fpBezTangent(e1.p0, e1.p1, e1.p2, e1.p3, 1.0f));
    } else if (u >= 1.0f - 1e-5f) {
        rawN = cross(fpBezTangent(e0.p0, e0.p1, e0.p2, e0.p3, 1.0f), fpBezTangent(e1.p0, e1.p1, e1.p2, e1.p3, 0.0f));
    } else {
        float3 dA = fpBezDeriv(e0.p0, e0.p1, e0.p2, e0.p3, u);
        float3 dB = -fpBezDeriv(e1.p0, e1.p1, e1.p2, e1.p3, 1.0f - u);
        rawN = cross(lerp(dA, dB, v), B - A);
    }
    FpSurfSample res;
    res.pos  = pos;
    res.norm = fpSafeNorm(rawN);
    return res;
}

inline float3 fpCoreEvalOrgPentPos(StructuredBuffer<float4> cageVerts,
                                   StructuredBuffer<float4> cageEdges,
                                   StructuredBuffer<uint4> cellDefs,
                                   uint edgeCount, uint ci, float x, float y, float3 refP) {
    float d[5];
    float minD = 1e9f;
    uint minK = 0u;
    for (uint i = 0u; i < 5u; ++i) {
        uint j = (i + 1u) % 5u;
        float ax = FP_PENT_VX[i], ay = FP_PENT_VY[i], bx = FP_PENT_VX[j], by = FP_PENT_VY[j];
        d[i] = abs(((ay - by) * x + (bx - ax) * y + (ax * by - bx * ay)) * FP_PENT_SCALE);
        if (d[i] < minD) { minD = d[i]; minK = i; }
    }
    if (minD < 1e-5f) {
        float dp = d[(minK + 4u) % 5u], dn = d[(minK + 1u) % 5u];
        uint pack = fpCoreCellEdge(cellDefs, ci, minK);
        return fpCoreEvalOrgEdgeExact(cageVerts, cageEdges, pack, fpCoreOrgBezierT(cageEdges, edgeCount, pack, dp / max(dp + dn, 1e-12f)));
    }
    float3 acc = float3(0.0f, 0.0f, 0.0f);
    float sumW = 0.0f;
    for (uint k = 0u; k < 5u; ++k) {
        uint prev = (k + 4u) % 5u, next = (k + 1u) % 5u;
        uint opp0 = (k + 3u) % 5u, opp1 = (k + 2u) % 5u;
        float product = d[prev] * d[next] * d[opp1] * d[opp0];
        float w = product * product;
        uint curPack = fpCoreCellEdge(cellDefs, ci, k);
        float s = fpCoreOrgBezierT(cageEdges, edgeCount, curPack, d[prev] / max(d[prev] + d[next], 1e-12f));
        float d2 = d[opp1], d3 = d[opp0];
        float h = d[k] / max(d[k] + FP_PENT_ALPHAH * (d2 * d3) / max(d2 + d3, 1e-12f), 1e-12f);

        FpCubic eCur  = fpOrgShiftEdge(fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, curPack), refP);
        FpCubic ePrev = fpOrgShiftEdge(fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, fpCoreCellEdge(cellDefs, ci, prev)), refP);
        FpCubic eNext = fpOrgShiftEdge(fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, fpCoreCellEdge(cellDefs, ci, next)), refP);
        FpCubic eOpp0 = fpOrgShiftEdge(fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, fpCoreCellEdge(cellDefs, ci, opp0)), refP);
        FpCubic eOpp1 = fpOrgShiftEdge(fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, fpCoreCellEdge(cellDefs, ci, opp1)), refP);
        FpOrgEdgeCD cd = fpOrgEdgeCD(ePrev, eCur, eNext);

        float3 A = fpBezEval(eCur.p0, eCur.p1, eCur.p2, eCur.p3, s);
        float3 opP0 = eOpp0.p3;
        float3 opP1 = fpBezEval(eOpp0.p0, eOpp0.p1, eOpp0.p2, opP0, 0.5f);
        float3 opP2 = eOpp0.p0;
        float3 opP3 = fpBezEval(eOpp1.p0, eOpp1.p1, eOpp1.p2, opP2, 0.5f);
        float3 opP4 = eOpp1.p0;
        float3 B = fpLagrange5(opP0, opP1, opP2, opP3, opP4, s);

        float3 chord = B - A;
        float3 rawDA = fpBezEval(fpOrgLoadB0(ePrev, eCur), cd.d0, cd.d1, fpOrgLoadB3(eCur, eNext), s) * 3.0f;
        float3 tCur = fpBezTangent(eCur.p0, eCur.p1, eCur.p2, eCur.p3, s);
        float3 chordPerp = chord - tCur * dot(chord, tCur);
        float3 daPerp = rawDA - tCur * dot(rawDA, tCur);
        float3 dirA = fpSafeNorm(daPerp / max(length(rawDA), 1e-12f) + fpSafeUnit(chordPerp) * 0.05f);
        float3 dA = dirA * fpIdealSpeed(chord, dirA);

        float3 dB0 = fpSafeNorm(ePrev.p0 - ePrev.p1);
        float3 dB1 = fpSafeNorm(eNext.p3 - eNext.p2);
        float3 dirB = fpSafeNorm(lerp(dB0, dB1, s));
        float3 dB = dirB * fpIdealSpeed(-chord, -dirB);

        float3 Rk = fpHermiteEval(A, B, dA, dB, h);
        acc += Rk * w;
        sumW += w;
    }
    return refP + acc / max(sumW, 1e-24f);
}

inline FpSurfSample fpCoreEvalOrgPent(StructuredBuffer<float4> cageVerts,
                                      StructuredBuffer<float4> cageEdges,
                                      StructuredBuffer<uint4> cellDefs,
                                      uint edgeCount, uint ci, float x, float y) {
    float3 refP = fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, fpCoreCellEdge(cellDefs, ci, 0u)).p0;
    float d[5];
    float minD = 1e9f;
    uint minK = 0u;
    for (uint i = 0u; i < 5u; ++i) {
        uint j = (i + 1u) % 5u;
        float ax = FP_PENT_VX[i], ay = FP_PENT_VY[i], bx = FP_PENT_VX[j], by = FP_PENT_VY[j];
        d[i] = abs(((ay - by) * x + (bx - ax) * y + (ax * by - bx * ay)) * FP_PENT_SCALE);
        if (d[i] < minD) { minD = d[i]; minK = i; }
    }
    float3 pos = fpCoreEvalOrgPentPos(cageVerts, cageEdges, cellDefs, edgeCount, ci, x, y, refP);
    float3 n = float3(0.0f, 0.0f, 0.0f);
    if (minD <= 1e-4f) {
        uint k = minK, prev = (k + 4u) % 5u, next = (k + 1u) % 5u;
        uint curPack = fpCoreCellEdge(cellDefs, ci, k);
        float s = fpCoreOrgBezierT(cageEdges, edgeCount, curPack, d[prev] / max(d[prev] + d[next], 1e-12f));
        FpCubic eCur  = fpOrgShiftEdge(fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, curPack), refP);
        FpCubic ePrev = fpOrgShiftEdge(fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, fpCoreCellEdge(cellDefs, ci, prev)), refP);
        FpCubic eNext = fpOrgShiftEdge(fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, fpCoreCellEdge(cellDefs, ci, next)), refP);
        FpOrgEdgeCD cd = fpOrgEdgeCD(ePrev, eCur, eNext);
        float3 tU = fpBezDeriv(eCur.p0, eCur.p1, eCur.p2, eCur.p3, s);
        float3 tV = fpBezEval(fpOrgLoadB0(ePrev, eCur), cd.d0, cd.d1, fpOrgLoadB3(eCur, eNext), s) * 3.0f;
        n = cross(tU, tV);
    } else {
        float h = min(2e-3f, 0.25f * minD);
        float3 du = fpCoreEvalOrgPentPos(cageVerts, cageEdges, cellDefs, edgeCount, ci, x + h, y, refP)
                  - fpCoreEvalOrgPentPos(cageVerts, cageEdges, cellDefs, edgeCount, ci, x - h, y, refP);
        float3 dv = fpCoreEvalOrgPentPos(cageVerts, cageEdges, cellDefs, edgeCount, ci, x, y + h, refP)
                  - fpCoreEvalOrgPentPos(cageVerts, cageEdges, cellDefs, edgeCount, ci, x, y - h, refP);
        n = cross(du, dv);
    }
    FpSurfSample res;
    res.pos  = pos;
    res.norm = fpSafeNorm(n);
    return res;
}

inline FpSurfSample fpCoreEvalOrganicAlias(StructuredBuffer<float4> cageVerts,
                                           StructuredBuffer<float4> cageEdges,
                                           StructuredBuffer<uint4> cellDefs,
                                           uint edgeCount,
                                           uint ci,
                                           uint4 task,
                                           bool needPos) {
    float u = asfloat(task.z);
    float v = asfloat(task.w);
    uint4 d0 = cellDefs[ci * 2u];
    uint4 d1 = cellDefs[ci * 2u + 1u];
    uint sides = d0.x;
    float flipSign = ((d0.y & 1u) != 0u) ? -1.0f : 1.0f;

    FpSurfSample outS;
    outS.pos  = float3(0.0f, 0.0f, 0.0f);
    outS.norm = float3(0.0f, 1.0f, 0.0f);

    if (sides == 6u) {
        FpCubic eA = fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, d0.z);
        FpCubic eB = fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, d0.w);
        FpCubic eC = fpCoreLoadCageEdgeCubicOrg(cageVerts, cageEdges, d1.x);
        float3 p0 = fpBezEval(eA.p0, eA.p1, eA.p2, eA.p3, float(d1.y) * (1.0f / 65535.0f));
        float3 p1 = fpBezEval(eB.p0, eB.p1, eB.p2, eB.p3, float(d1.z) * (1.0f / 65535.0f));
        float3 p2 = fpBezEval(eC.p0, eC.p1, eC.p2, eC.p3, float(d1.w) * (1.0f / 65535.0f));
        outS.norm = fpSafeNorm(cross(p1 - p0, p2 - p0)) * flipSign;
        if (needPos) {
            outS.pos = fpCoreEvalOrgEdgeExact(cageVerts, cageEdges, task.w,
                                              fpCoreOrgBezierT(cageEdges, edgeCount, task.w, u));
        }
        return outS;
    }

    if (sides == 4u || sides == 2u) {
        float first = fpCoreOrgBezierT(cageEdges, edgeCount, d0.z, u);
        float last  = 1.0f - fpCoreOrgBezierT(cageEdges, edgeCount, (sides == 4u) ? d1.x : d0.w, 1.0f - u);
        float mappedU = lerp(first, last, v);
        if (sides == 4u) {
            v = lerp(1.0f - fpCoreOrgBezierT(cageEdges, edgeCount, d1.y, 1.0f - v),
                     fpCoreOrgBezierT(cageEdges, edgeCount, d0.w, v), u);
        }
        u = mappedU;
    } else if (sides == 3u) {
        if (v <= 1e-6f) {
            u = fpCoreOrgBezierT(cageEdges, edgeCount, d0.z, u);
        } else if (u + v >= 0.999999f) {
            v = fpCoreOrgBezierT(cageEdges, edgeCount, d0.w, v);
            u = 1.0f - v;
        } else if (u <= 1e-6f) {
            v = 1.0f - fpCoreOrgBezierT(cageEdges, edgeCount, d1.x, 1.0f - v);
        } else {
            float2 uv = fpCoreOrgGridTriangle(cageVerts, cageEdges, edgeCount, uint3(d0.z, d0.w, d1.x), u, v);
            u = uv.x;
            v = uv.y;
        }
    }

    FpSurfSample s;
    if (sides == 4u)      s = fpCoreEvalOrgQuad(cageVerts, cageEdges, cellDefs, ci, u, v);
    else if (sides == 3u) s = fpCoreEvalOrgTri(cageVerts, cageEdges, cellDefs, ci, u, v);
    else if (sides == 5u) s = fpCoreEvalOrgPent(cageVerts, cageEdges, cellDefs, edgeCount, ci, u, v);
    else                  s = fpCoreEvalOrgDigon(cageVerts, cageEdges, cellDefs, ci, u, v);
    outS.pos  = s.pos;
    outS.norm = s.norm * flipSign;
    return outS;
}
