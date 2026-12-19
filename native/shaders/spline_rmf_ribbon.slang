#include "common.slang"

// Unified GPU RMF-Ribbon SplinePatch Compute Pipeline (SYNC-006)
// Exact Slang SM 6.6 Bindless port of index.html #frame-fast-patch-wgsl (commit 47481f3):
//   Pass 1: csPrepEdges   -> 16-step Bishop/RMF frame + arc-length tables (EDGE_STRIDE = 21)
//   Pass 2: csPrepCells   -> Cross-field + translation/ruled/tri/digon/pent packets (CELL_STRIDE = 36)
//   Pass 3: csEvalAliases -> Direct VRAM GpuVertex[] output (pos + Oct16 normal + UV + edgeFlags, zero CPU readback!)

static const uint  RMF_N       = 16u;
static const uint  EDGE_STRIDE = 21u;
static const uint  CELL_STRIDE = 36u;
static const float RMF_PI      = 3.14159265359f;

struct RmfPush {
    uint cageVertsSrv;    // StructuredBuffer<float4>
    uint cageEdgesSrv;    // StructuredBuffer<float4>
    uint edgeTablesBuf;   // UAV (Pass 1) or SRV (Pass 2/3) of float4
    uint cellDefsSrv;     // StructuredBuffer<uint4>
    uint cellPacketsBuf;  // UAV (Pass 2) or SRV (Pass 3) of float4
    uint aliasTasksSrv;   // StructuredBuffer<uint4>
    uint aliasMetaSrv;    // StructuredBuffer<float4> (xy = uv, z = asfloat(edgeFlags), w = 0)
    uint outVerticesUav;  // RWStructuredBuffer<GpuVertex>
    uint edgeCount;
    uint cellCount;
    uint aliasCount;
    float posScale;       // Unit scale (e.g. 0.001 for mm -> meters, or 1.0)
};
ConstantBuffer<RmfPush> gPush : register(b0);

inline float3 safeUnit(float3 v) {
    float l2 = dot(v, v);
    return l2 > 1e-24f ? (v * rsqrt(l2)) : float3(0.0f, 0.0f, 0.0f);
}

inline float3 safeNorm(float3 v) {
    float l2 = dot(v, v);
    return l2 > 1e-24f ? (v * rsqrt(l2)) : float3(0.0f, 1.0f, 0.0f);
}

inline float3 perpVec(float3 v, float3 axis) {
    return v - axis * dot(v, axis);
}

inline float s5(float t) {
    float x = saturate(t);
    return x * x * x * (x * (x * 6.0f - 15.0f) + 10.0f);
}

inline float3 bezEval(float3 p0, float3 p1, float3 p2, float3 p3, float t) {
    if (t <= 0.0f) return p0;
    if (t >= 1.0f) return p3;
    float s = 1.0f - t;
    return p0 + (p1 - p0) * (3.0f * s * s * t) + (p2 - p0) * (3.0f * s * t * t) + (p3 - p0) * (t * t * t);
}

inline float3 bezDeriv(float3 p0, float3 p1, float3 p2, float3 p3, float t) {
    float s = 1.0f - t;
    return (p1 - p0) * (3.0f * s * s) + (p2 - p1) * (6.0f * s * t) + (p3 - p2) * (3.0f * t * t);
}

inline float3 bezTangent(float3 p0, float3 p1, float3 p2, float3 p3, float t) {
    float3 d = bezDeriv(p0, p1, p2, p3, t);
    float ch = max(1e-12f, length(p3 - p0));
    if (length(d) > 1e-6f * ch) return safeUnit(d);
    if (t <= 0.5f) {
        float3 d1 = p2 - p0;
        if (length(d1) > 1e-6f * ch) return safeUnit(d1);
        return safeUnit(p3 - p0);
    }
    float3 d2 = p3 - p1;
    if (length(d2) > 1e-6f * ch) return safeUnit(d2);
    return safeUnit(p3 - p0);
}

inline float3 hermiteEval(float3 A, float3 B, float3 dA, float3 dB, float s) {
    if (s <= 0.0f) return A;
    if (s >= 1.0f) return B;
    float s2 = s * s;
    float s3 = s2 * s;
    return A + (B - A) * (3.0f * s2 - 2.0f * s3) + dA * (s3 - 2.0f * s2 + s) + dB * (s3 - s2);
}

inline float idealSpeed(float3 chord, float3 dir) {
    float L = length(chord);
    if (L < 1e-12f) return 0.0f;
    float dp = saturate(dot(dir, chord) / L);
    return (2.0f * L) / (1.0f + dp);
}

inline float3 slerpDir(float3 a, float3 b, float t, float3 fallbackMid) {
    float dp = clamp(dot(a, b), -1.0f, 1.0f);
    if (dp > 0.99999f) return safeUnit(lerp(a, b, t));
    if (dp < -0.99999f) {
        float3 mid = perpVec(fallbackMid, a);
        if (length(mid) < 1e-6f) {
            float3 ax = (abs(a.x) < 0.8f) ? float3(1.0f, 0.0f, 0.0f) : float3(0.0f, 1.0f, 0.0f);
            mid = perpVec(ax, a);
        }
        mid = safeUnit(mid);
        float ang = RMF_PI * t;
        return safeUnit(a * cos(ang) + mid * sin(ang));
    }
    float ang  = acos(dp);
    float invS = 1.0f / max(1e-12f, sin(ang));
    return safeUnit(a * (sin((1.0f - t) * ang) * invS) + b * (sin(t * ang) * invS));
}

inline float3 angularBlend(float3 a, float3 b, float w) {
    return slerpDir(a, b, w, a + b);
}

inline bool isCanonicalEdge(float3 p0, float3 p3) {
    if (p0.x != p3.x) return p0.x < p3.x;
    if (p0.y != p3.y) return p0.y < p3.y;
    return p0.z <= p3.z;
}

struct RMFQuery    { float3 t; float3 r; float3 s; float f; };
struct CrossSample { float3 d; float3 R; float3 T; float f; };
struct CrossBuild  { float4 p0; float4 p1; float4 p2; };

// =============================================================================
// PASS 1: csPrepEdges — Canonical 16-Step Bishop/RMF Frame & Arc-Length Tables
// =============================================================================

[shader("compute")]
[numthreads(64, 1, 1)]
void csPrepEdges(uint3 dtid : SV_DispatchThreadID) {
    uint ei = dtid.x;
    if (ei >= gPush.edgeCount) return;

    StructuredBuffer<float4>   cageVerts  = ResourceDescriptorHeap[gPush.cageVertsSrv];
    StructuredBuffer<float4>   cageEdges  = ResourceDescriptorHeap[gPush.cageEdgesSrv];
    RWStructuredBuffer<float4> edgeTables = ResourceDescriptorHeap[gPush.edgeTablesBuf];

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

    bool flipped = !isCanonicalEdge(p0, p3);
    float3 c0 = flipped ? p3 : p0;
    float3 c1 = flipped ? p2 : p1;
    float3 c2 = flipped ? p1 : p2;
    float3 c3 = flipped ? p0 : p3;

    float3 q0 = float3(0, 0, 0);
    float3 q1 = c1 - c0;
    float3 q2 = c2 - c0;
    float3 q3 = c3 - c0;

    float3 pts[17];
    float3 T[17];
    float  cum[17];
    cum[0] = 0.0f;
    for (uint i = 0u; i <= RMF_N; ++i) {
        float u = float(i) / float(RMF_N);
        pts[i] = bezEval(q0, q1, q2, q3, u);
        T[i]   = bezTangent(q0, q1, q2, q3, u);
        if (i > 0u) cum[i] = cum[i - 1u] + length(pts[i] - pts[i - 1u]);
    }
    float totalLen = max(cum[RMF_N], 1e-12f);
    float invTotal = 1.0f / totalLen;

    float3 t0 = T[0];
    float3 rPrev = (abs(t0.x) < 0.8f)
        ? safeUnit(float3(1.0f - t0.x * t0.x, -t0.y * t0.x, -t0.z * t0.x))
        : safeUnit(float3(-t0.x * t0.y, 1.0f - t0.y * t0.y, -t0.z * t0.y));

    uint eb = ei * EDGE_STRIDE;
    edgeTables[eb + 0u] = float4(p0, totalLen);
    edgeTables[eb + 1u] = float4(p1, flipped ? 1.0f : 0.0f);
    edgeTables[eb + 2u] = float4(p2, straight ? 1.0f : 0.0f);
    edgeTables[eb + 3u] = float4(p3, 0.0f);
    edgeTables[eb + 4u] = float4(rPrev, 0.0f);

    for (uint i = 0u; i < RMF_N; ++i) {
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
        rN = safeUnit(rN - tn * dot(rN, tn));
        rPrev = rN;
        edgeTables[eb + 4u + i + 1u] = float4(rN, cum[i + 1u] * invTotal);
    }
}

// =============================================================================
// Shared SRV Edge/RMF Query Helpers for Pass 2 (csPrepCells) & Pass 3 (csEvalAliases)
// =============================================================================

inline void loadEdgePtsSrv(StructuredBuffer<float4> edgeTables, uint packed, out float3 cp[4]) {
    uint eb  = (packed >> 1u) * EDGE_STRIDE;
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

inline float edgeLenSrv(StructuredBuffer<float4> edgeTables, uint packed) {
    return edgeTables[(packed >> 1u) * EDGE_STRIDE].w;
}

inline float arcToBezSrv(StructuredBuffer<float4> edgeTables, uint packed, float sIn) {
    float s = saturate(sIn);
    if (s <= 0.0f) return 0.0f;
    if (s >= 1.0f) return 1.0f;
    uint eb = (packed >> 1u) * EDGE_STRIDE;
    if (edgeTables[eb + 2u].w > 0.5f) return s;
    bool rev       = (packed & 1u) != 0u;
    bool canonFlip = edgeTables[eb + 1u].w > 0.5f;
    bool flipQuery = (rev != canonFlip);
    float tgt = flipQuery ? (1.0f - s) : s;
    uint lo = 0u;
    uint hi = RMF_N;
    [unroll]
    for (uint step = 0u; step < 4u; ++step) {
        uint mid = (lo + hi) >> 1u;
        if (edgeTables[eb + 4u + mid].w <= tgt) lo = mid; else hi = mid;
    }
    float c0 = edgeTables[eb + 4u + lo].w;
    float c1 = edgeTables[eb + 4u + hi].w;
    float frac = (c1 > c0 + 1e-12f) ? ((tgt - c0) / (c1 - c0)) : 0.0f;
    float tc = (float(lo) + frac) / float(RMF_N);
    return flipQuery ? (1.0f - tc) : tc;
}

// BUG-C011: Canonical intrinsic-edge Bezier evaluator for shared patch boundary seams.
// Evaluating strictly in the edge's intrinsic a0->a3 orientation with dyadic 2^14 snapping
// eliminates 1-ULP (k/N vs 1-(N-k)/N) and reversed-anchor endpoint mismatches across adjacent cells.
inline float3 evalEdgeCanonicalArcSrv(StructuredBuffer<float4> edgeTables, uint packed, float sIn) {
    uint eb        = (packed >> 1u) * EDGE_STRIDE;
    bool rev       = (packed & 1u) != 0u;
    bool canonFlip = edgeTables[eb + 1u].w > 0.5f;
    float3 a0 = edgeTables[eb + 0u].xyz;
    float3 a1 = edgeTables[eb + 1u].xyz;
    float3 a2 = edgeTables[eb + 2u].xyz;
    float3 a3 = edgeTables[eb + 3u].xyz;
    float sEdge = rev ? (1.0f - saturate(sIn)) : saturate(sIn);
    if (sEdge <= 1e-6f) return a0;
    if (sEdge >= 1.0f - 1e-6f) return a3;
    sEdge = round(sEdge * 16384.0f) * (1.0f / 16384.0f);
    float tEdge = sEdge;
    if (edgeTables[eb + 2u].w <= 0.5f) {
        float tgt = canonFlip ? (1.0f - sEdge) : sEdge;
        uint lo = 0u, hi = RMF_N;
        [unroll]
        for (uint step = 0u; step < 4u; ++step) {
            uint mid = (lo + hi) >> 1u;
            if (edgeTables[eb + 4u + mid].w <= tgt) lo = mid; else hi = mid;
        }
        float c0 = edgeTables[eb + 4u + lo].w;
        float c1 = edgeTables[eb + 4u + hi].w;
        float frac = (c1 > c0 + 1e-12f) ? ((tgt - c0) / (c1 - c0)) : 0.0f;
        float tc = (float(lo) + frac) / float(RMF_N);
        tEdge = canonFlip ? (1.0f - tc) : tc;
    }
    return bezEval(a0, a1, a2, a3, tEdge);
}

inline RMFQuery queryRMFSrv(StructuredBuffer<float4> edgeTables, uint packed, float tIn) {
    uint eb        = (packed >> 1u) * EDGE_STRIDE;
    bool rev       = (packed & 1u) != 0u;
    bool canonFlip = edgeTables[eb + 1u].w > 0.5f;
    float t        = saturate(tIn);
    bool flipQuery = (rev != canonFlip);
    float tc       = flipQuery ? (1.0f - t) : t;
    float x        = tc * float(RMF_N);
    uint idx       = min(RMF_N - 1u, uint(floor(x)));
    float frac     = x - float(idx);
    float4 s0      = edgeTables[eb + 4u + idx];
    float4 s1      = edgeTables[eb + 4u + idx + 1u];
    float3 cp[4];
    loadEdgePtsSrv(edgeTables, packed, cp);
    float3 tv   = bezTangent(cp[0], cp[1], cp[2], cp[3], t);
    float3 rRaw = lerp(s0.xyz, s1.xyz, frac);
    float3 rv   = safeUnit(rRaw - tv * dot(rRaw, tv));
    float3 sv   = cross(tv, rv);
    float cf    = lerp(s0.w, s1.w, frac);
    RMFQuery q;
    q.t = tv; q.r = rv; q.s = sv; q.f = flipQuery ? (1.0f - cf) : cf;
    return q;
}

inline CrossSample evalCrossSrv(StructuredBuffer<float4> edgeTables, uint packed, float4 p0, float4 p1, float4 p2, float t) {
    RMFQuery q = queryRMFSrv(edgeTables, packed, t);
    float g0 = p0.x, g1 = p0.y, phi0 = p0.z, dPhi = p0.w;
    float3 d0Dir = p1.xyz; float wWorld = p1.w;
    float3 d1Dir = p2.xyz;
    float phi = phi0 + q.f * dPhi;
    float3 rB = q.r * cos(phi) + q.s * sin(phi);
    float sn0 = sin(g0), sn1 = sin(g1);
    float cg, sg;
    if (sn0 >= 1e-6f && sn1 >= 1e-6f) {
        float num = (1.0f - q.f) * cos(g0) * sn1 + q.f * cos(g1) * sn0;
        float s01 = sn0 * sn1;
        float hyp = max(1e-12f, sqrt(num * num + s01 * s01));
        cg = num / hyp; sg = s01 / hyp;
    } else {
        float g = g0 + q.f * (g1 - g0);
        cg = cos(g); sg = sin(g);
    }
    float3 dB = q.t * cg + rB * sg;
    CrossSample cs;
    if (wWorld <= 1e-6f) { cs.d = dB; cs.R = rB; cs.T = q.t; cs.f = q.f; return cs; }
    float3 dW = slerpDir(d0Dir, d1Dir, q.f, d0Dir + d1Dir);
    float3 rW = safeUnit(dW - q.t * dot(dW, q.t));
    if (wWorld >= 1.0f - 1e-6f) { cs.d = dW; cs.R = rW; cs.T = q.t; cs.f = q.f; return cs; }
    float3 R = angularBlend(rB, rW, wWorld);
    float3 dMix = angularBlend(dB, dW, wWorld);
    float dT = dot(dMix, q.t);
    float dR = max(0.0f, dot(dMix, R));
    float3 proj = q.t * dT + R * dR;
    cs.d = (length(proj) > 1e-6f) ? safeUnit(proj) : R;
    cs.R = R; cs.T = q.t; cs.f = q.f;
    return cs;
}

inline CrossBuild buildCrossParamsSrv(StructuredBuffer<float4> edgeTables, uint packed,
                                      float3 d0Dir, float3 d1Dir, float3 fallbackInward, bool allowWorld) {
    RMFQuery f0 = queryRMFSrv(edgeTables, packed, 0.0f);
    RMFQuery f1 = queryRMFSrv(edgeTables, packed, 1.0f);
    float g0 = acos(clamp(dot(d0Dir, f0.t), -1.0f, 1.0f));
    float g1 = acos(clamp(dot(d1Dir, f1.t), -1.0f, 1.0f));
    float3 n0pRaw = perpVec(d0Dir, f0.t);
    float3 n1pRaw = perpVec(d1Dir, f1.t);
    float l0 = length(n0pRaw), l1 = length(n1pRaw);
    float phi0 = 0.0f, dPhi = 0.0f;
    if (l0 > 1e-5f && l1 > 1e-5f) {
        float3 n0p = n0pRaw / l0;
        float3 n1p = n1pRaw / l1;
        phi0 = atan2(dot(n0p, f0.s), dot(n0p, f0.r));
        dPhi = atan2(dot(n1p, f1.s), dot(n1p, f1.r)) - phi0;
        if (dPhi > RMF_PI)  dPhi -= 2.0f * RMF_PI;
        if (dPhi <= -RMF_PI) dPhi += 2.0f * RMF_PI;
    } else if (l0 > 1e-5f) {
        float3 n0p = n0pRaw / l0;
        phi0 = atan2(dot(n0p, f0.s), dot(n0p, f0.r));
        g1   = RMF_PI * 0.5f;
    } else if (l1 > 1e-5f) {
        float3 n1p = n1pRaw / l1;
        phi0 = atan2(dot(n1p, f1.s), dot(n1p, f1.r));
        g0   = RMF_PI * 0.5f;
    } else {
        RMFQuery fm = queryRMFSrv(edgeTables, packed, 0.5f);
        float3 cp[4];
        loadEdgePtsSrv(edgeTables, packed, cp);
        float3 hint = perpVec(lerp(cp[0], cp[3], 0.5f) - bezEval(cp[0], cp[1], cp[2], cp[3], 0.5f), fm.t);
        if (length(hint) < 1e-6f) hint = perpVec(fallbackInward, fm.t);
        if (length(hint) > 1e-6f) {
            hint = safeUnit(hint);
            phi0 = atan2(dot(hint, fm.s), dot(hint, fm.r));
        }
        g0 = RMF_PI * 0.5f;
        g1 = RMF_PI * 0.5f;
    }
    float wWorld = 0.0f;
    if (allowWorld && l0 > 1e-5f && l1 > 1e-5f) {
        float3 d0B1 = f1.t * cos(g0) + (f1.r * cos(phi0) + f1.s * sin(phi0)) * sin(g0);
        float eW = acos(clamp(dot(d0Dir, d1Dir), -1.0f, 1.0f));
        float eB = acos(clamp(dot(d0B1, d1Dir), -1.0f, 1.0f));
        if (eB > 1e-5f && eW < 0.35f && eW < 0.45f * eB) {
            float minWorldSin = 1.0f;
            for (uint i = 1u; i < 8u; ++i) {
                RMFQuery qt = queryRMFSrv(edgeTables, packed, float(i) * 0.125f);
                float3 wt = slerpDir(d0Dir, d1Dir, qt.f, d0Dir + d1Dir);
                minWorldSin = min(minWorldSin, length(cross(wt, qt.t)));
            }
            if (minWorldSin > 0.15f) {
                float ratio = eW / (eB + 1e-12f);
                wWorld = (1.0f - s5((ratio - 0.15f) / 0.30f)) *
                         (1.0f - s5((eW - 0.12f) / 0.23f)) *
                         s5((minWorldSin - 0.15f) / 0.25f);
            }
        }
    }
    CrossBuild cb;
    cb.p0 = float4(g0, g1, phi0, dPhi);
    cb.p1 = float4(d0Dir, wWorld);
    cb.p2 = float4(d1Dir, 0.0f);
    return cb;
}

inline float4 lineWeights(float3 cp[4]) {
    float3 d = cp[3] - cp[0];
    float l2 = dot(d, d);
    if (l2 <= 1e-20f) return float4(-1, -1, -1, -1);
    float w1 = dot(cp[1] - cp[0], d) / l2;
    float w2 = dot(cp[2] - cp[0], d) / l2;
    if (w1 < -1e-5f || w2 > 1.0f + 1e-5f || w2 < w1 - 1e-5f) return float4(-1, -1, -1, -1);
    float tol = 1e-4f * sqrt(l2);
    if (length((cp[1] - cp[0]) - d * w1) > tol || length((cp[2] - cp[0]) - d * w2) > tol) return float4(-1, -1, -1, -1);
    return float4(1.0f, w1, w2, 0.0f);
}

inline float3 aimInPlane(float3 cVec, float3 T, float3 R) {
    float cT = dot(cVec, T);
    float cR = dot(cVec, R);
    float m  = sqrt(cT * cT + cR * cR);
    return (m > 1e-6f) ? (T * (cT / m) + R * (cR / m)) : R;
}

// =============================================================================
// PASS 2: csPrepCells — Cross-Field & Patch Packet Preparation (CELL_STRIDE = 36)
// =============================================================================

inline bool prepareRevolution(RWStructuredBuffer<float4> cellPackets, uint base, float signFlip,
                               uint side, float3 a[4], float3 arc[4], float3 b[4], float3 back[4]) {
#include "frame_revolution.slang"
}

[shader("compute")]
[numthreads(64, 1, 1)]
void csPrepCells(uint3 dtid : SV_DispatchThreadID) {
    uint ci = dtid.x;
    if (ci >= gPush.cellCount) return;

    StructuredBuffer<float4>   edgeTables  = ResourceDescriptorHeap[gPush.edgeTablesBuf];
    StructuredBuffer<uint4>    cellDefs    = ResourceDescriptorHeap[gPush.cellDefsSrv];
    RWStructuredBuffer<float4> cellPackets = ResourceDescriptorHeap[gPush.cellPacketsBuf];

    uint4 d0 = cellDefs[ci * 2u];
    uint4 d1 = cellDefs[ci * 2u + 1u];
    uint sides = d0.x;
    uint flags = d0.y;
    float flipSign = ((flags & 1u) != 0u) ? -1.0f : 1.0f;
    uint base = ci * CELL_STRIDE;

    if (sides == 6u) {
        float3 eA[4], eB[4], eC[4];
        loadEdgePtsSrv(edgeTables, d0.z, eA);
        loadEdgePtsSrv(edgeTables, d0.w, eB);
        loadEdgePtsSrv(edgeTables, d1.x, eC);
        float3 p0 = bezEval(eA[0], eA[1], eA[2], eA[3], float(d1.y) * (1.0f / 65535.0f));
        float3 p1 = bezEval(eB[0], eB[1], eB[2], eB[3], float(d1.z) * (1.0f / 65535.0f));
        float3 p2 = bezEval(eC[0], eC[1], eC[2], eC[3], float(d1.w) * (1.0f / 65535.0f));
        float3 n  = safeNorm(cross(p1 - p0, p2 - p0)) * flipSign;
        cellPackets[base + 0u] = float4(n, flipSign);
        return;
    }

    uint ePack[5] = {d0.z, d0.w, d1.x, d1.y, d1.z};
    float3 center = float3(0, 0, 0);
    for (uint k = 0u; k < sides; ++k) {
        float3 cp[4];
        loadEdgePtsSrv(edgeTables, ePack[k], cp);
        center += cp[0];
    }
    center /= float(sides);

    // Exact translation & ruled-surface quad shortcuts
    if (sides == 4u) {
        float3 e0[4], e1[4], e2[4], e3[4];
        loadEdgePtsSrv(edgeTables, ePack[0], e0);
        loadEdgePtsSrv(edgeTables, ePack[1], e1);
        loadEdgePtsSrv(edgeTables, ePack[2], e2);
        loadEdgePtsSrv(edgeTables, ePack[3], e3);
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
        float4 wR0 = lineWeights(e1);
        float3 e3Rev[4] = {e3[3], e3[2], e3[1], e3[0]};
        float4 wL0 = lineWeights(e3Rev);
        if (wR0.x > 0.5f && wL0.x > 0.5f && abs(wR0.y - wL0.y) < 1e-4f && abs(wR0.z - wL0.z) < 1e-4f) {
            cellPackets[base + 0u] = float4(flipSign, 2.0f, 0.0f, 0.0f);
            cellPackets[base + 1u] = float4(wR0.y, wR0.z, 0.0f, 0.0f);
            return;
        }
        float4 wR1 = lineWeights(e2);
        float3 e0Rev[4] = {e0[3], e0[2], e0[1], e0[0]};
        float4 wL1 = lineWeights(e0Rev);
        if (wR1.x > 0.5f && wL1.x > 0.5f && abs(wR1.y - wL1.y) < 1e-4f && abs(wR1.z - wL1.z) < 1e-4f) {
            cellPackets[base + 0u] = float4(flipSign, 2.0f, 1.0f, 0.0f);
            cellPackets[base + 1u] = float4(wR1.y, wR1.z, 0.0f, 0.0f);
            return;
        }
        if (prepareRevolution(cellPackets, base, flipSign, 0u, e0, e1, e2, e3)) return;
        if (prepareRevolution(cellPackets, base, flipSign, 1u, e1, e2, e3, e0)) return;
        if (d1.w == 1u) {
            cellPackets[base] = float4(flipSign, 5.0f, 0.0f, 0.0f);
            return;
        }
    }

    CrossBuild cbs[5];
    float3 d0Vecs[5];
    float3 d1Vecs[5];
    bool   d0H[5];
    bool   d1H[5];
    float3 vNorms[5];
    bool allowWorld = (sides != 2u);

    for (uint k = 0u; k < sides; ++k) {
        float3 cur[4], prev[4], next[4];
        loadEdgePtsSrv(edgeTables, ePack[k], cur);
        loadEdgePtsSrv(edgeTables, ePack[(k + sides - 1u) % sides], prev);
        loadEdgePtsSrv(edgeTables, ePack[(k + 1u) % sides], next);
        float pCh = max(1e-12f, length(prev[3] - prev[0]));
        float nCh = max(1e-12f, length(next[3] - next[0]));
        float3 d0V = -bezDeriv(prev[0], prev[1], prev[2], prev[3], 1.0f);
        float3 d1V =  bezDeriv(next[0], next[1], next[2], next[3], 0.0f);
        bool has0 = length(d0V) > 1e-6f * pCh;
        bool has1 = length(d1V) > 1e-6f * nCh;
        float3 tPrev = -bezTangent(prev[0], prev[1], prev[2], prev[3], 1.0f);
        float3 tNext =  bezTangent(next[0], next[1], next[2], next[3], 0.0f);
        float3 d0Dir = has0 ? safeUnit(d0V) : tPrev;
        float3 d1Dir = has1 ? safeUnit(d1V) : tNext;
        d0Vecs[k] = d0V; d1Vecs[k] = d1V; d0H[k] = has0; d1H[k] = has1;
        if (sides == 5u) {
            float3 tCur = bezTangent(cur[0], cur[1], cur[2], cur[3], 0.0f);
            vNorms[k] = safeUnit(cross(tCur, tPrev));
        }
        cbs[k] = buildCrossParamsSrv(edgeTables, ePack[k], d0Dir, d1Dir,
                                     center - bezEval(cur[0], cur[1], cur[2], cur[3], 0.5f), allowWorld);
    }

    if (sides == 4u) {
        float Lu = 0.5f * (edgeLenSrv(edgeTables, ePack[0]) + edgeLenSrv(edgeTables, ePack[2]));
        float Lv = 0.5f * (edgeLenSrv(edgeTables, ePack[1]) + edgeLenSrv(edgeTables, ePack[3]));
        cellPackets[base + 0u] = float4(flipSign, 0.0f, Lu, Lv);
        for (uint k = 0u; k < 4u; ++k) {
            float3 cur[4], opp[4];
            loadEdgePtsSrv(edgeTables, ePack[k], cur);
            loadEdgePtsSrv(edgeTables, ePack[(k + 2u) % 4u], opp);
            float id0  = idealSpeed(opp[3] - cur[0], cbs[k].p1.xyz);
            float id1  = idealSpeed(opp[0] - cur[3], cbs[k].p2.xyz);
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
        float smoothC[3] = {0.0f, 0.0f, 0.0f};
        for (uint vIdx = 0u; vIdx < 3u; ++vIdx) {
            float3 prev[4], next[4];
            loadEdgePtsSrv(edgeTables, ePack[(vIdx + 2u) % 3u], prev);
            loadEdgePtsSrv(edgeTables, ePack[vIdx], next);
            float c = dot(-bezTangent(prev[0], prev[1], prev[2], prev[3], 1.0f),
                           bezTangent(next[0], next[1], next[2], next[3], 0.0f));
            smoothC[vIdx] = (c < -0.92f) ? s5((-0.92f - c) / 0.075f) : 0.0f;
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
        for (uint k = 0u; k < 3u; ++k) {
            float3 cur[4], prev[4], next[4];
            loadEdgePtsSrv(edgeTables, ePack[k], cur);
            loadEdgePtsSrv(edgeTables, ePack[(k + 2u) % 3u], prev);
            loadEdgePtsSrv(edgeTables, ePack[(k + 1u) % 3u], next);
            float pCh = max(1e-12f, length(prev[3] - prev[0]));
            float nCh = max(1e-12f, length(next[3] - next[0]));
            float3 oppV = prev[0];
            float3 c0 = oppV - cur[0];
            float3 c1 = oppV - cur[3];
            float id0  = idealSpeed(c0, cbs[k].p1.xyz);
            float id1  = idealSpeed(c1, cbs[k].p2.xyz);
            float tau0 = (d0H[k] && id0 > 1e-6f) ? (length(d0Vecs[k]) / max(id0, 1e-12f)) : 1.0f;
            float tau1 = (d1H[k] && id1 > 1e-6f) ? (length(d1Vecs[k]) / max(id1, 1e-12f)) : 1.0f;
            float3 arr0Vec = -bezDeriv(prev[0], prev[1], prev[2], prev[3], 0.0f);
            float3 arr1Vec =  bezDeriv(next[0], next[1], next[2], next[3], 1.0f);
            bool a0Has = length(arr0Vec) > 1e-6f * pCh;
            bool a1Has = length(arr1Vec) > 1e-6f * nCh;
            float3 arr0Dir = a0Has ? safeUnit(arr0Vec) : -bezTangent(prev[0], prev[1], prev[2], prev[3], 0.0f);
            float3 arr1Dir = a1Has ? safeUnit(arr1Vec) :  bezTangent(next[0], next[1], next[2], next[3], 1.0f);
            float aid0  = idealSpeed(-c0, -arr0Dir);
            float aid1  = idealSpeed(-c1, -arr1Dir);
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
        for (uint k = 0u; k < 2u; ++k) {
            uint sb = base + 1u + k * 4u;
            cellPackets[sb + 0u] = cbs[k].p0;
            cellPackets[sb + 1u] = cbs[k].p1;
            cellPackets[sb + 2u] = cbs[k].p2;
            cellPackets[sb + 3u] = float4(0, 0, 0, 0);
        }
        return;
    }

    if (sides == 5u) {
        cellPackets[base + 0u] = float4(flipSign, 0.0f, 0.0f, 0.0f);
        CrossSample midCross[5];
        for (uint k = 0u; k < 5u; ++k) {
            midCross[k] = evalCrossSrv(edgeTables, ePack[k], cbs[k].p0, cbs[k].p1, cbs[k].p2, 0.5f);
        }
        for (uint k = 0u; k < 5u; ++k) {
            float3 cur[4], prev[4], next[4], opp0[4], opp1[4];
            loadEdgePtsSrv(edgeTables, ePack[k], cur);
            loadEdgePtsSrv(edgeTables, ePack[(k + 4u) % 5u], prev);
            loadEdgePtsSrv(edgeTables, ePack[(k + 1u) % 5u], next);
            uint opp0Idx = (k + 3u) % 5u;
            uint opp1Idx = (k + 2u) % 5u;
            loadEdgePtsSrv(edgeTables, ePack[opp0Idx], opp0);
            loadEdgePtsSrv(edgeTables, ePack[opp1Idx], opp1);
            float3 P0 = opp0[3];
            float3 P1 = bezEval(opp0[0], opp0[1], opp0[2], opp0[3], 0.5f);
            float3 P2 = opp0[0];
            float3 P3 = bezEval(opp1[0], opp1[1], opp1[2], opp1[3], 0.5f);
            float3 P4 = opp1[0];
            float pCh = max(1e-12f, length(prev[3] - prev[0]));
            float nCh = max(1e-12f, length(next[3] - next[0]));
            float3 arr0Vec = -bezDeriv(prev[0], prev[1], prev[2], prev[3], 0.0f);
            float3 arr1Vec =  bezDeriv(next[0], next[1], next[2], next[3], 1.0f);
            bool a0Has = length(arr0Vec) > 1e-6f * pCh;
            bool a1Has = length(arr1Vec) > 1e-6f * nCh;
            float3 D0 = a0Has ? safeUnit(arr0Vec) : -bezTangent(prev[0], prev[1], prev[2], prev[3], 0.0f);
            float3 D4 = a1Has ? safeUnit(arr1Vec) :  bezTangent(next[0], next[1], next[2], next[3], 1.0f);
            CrossSample fOpp0 = midCross[opp0Idx];
            CrossSample fOpp1 = midCross[opp1Idx];
            float3 D1 = -aimInPlane(bezEval(cur[0], cur[1], cur[2], cur[3], 0.25f) - P1, fOpp0.T, fOpp0.R);
            float3 D3 = -aimInPlane(bezEval(cur[0], cur[1], cur[2], cur[3], 0.75f) - P3, fOpp1.T, fOpp1.R);
            float3 vn = vNorms[opp0Idx];
            float3 cm = P2 - bezEval(cur[0], cur[1], cur[2], cur[3], 0.5f);
            float3 avgR = fOpp0.R + fOpp1.R;
            float3 smoothFallback = (length(avgR) > 1e-4f) ? safeUnit(-avgR) : safeUnit(D0 + D4);
            float3 D2 = (length(vn) > 0.5f) ? safeUnit(perpVec(cm, vn)) : smoothFallback;
            if (dot(D2, cm) < 0.0f) D2 = -D2;
            float3 c0 = P0 - cur[0];
            float3 c1 = P4 - cur[3];
            float id0  = idealSpeed(c0, cbs[k].p1.xyz);
            float id1  = idealSpeed(c1, cbs[k].p2.xyz);
            float tau0 = (d0H[k] && id0 > 1e-6f) ? (length(d0Vecs[k]) / max(id0, 1e-12f)) : 1.0f;
            float tau1 = (d1H[k] && id1 > 1e-6f) ? (length(d1Vecs[k]) / max(id1, 1e-12f)) : 1.0f;
            float aid0  = idealSpeed(-c0, -D0);
            float aid1  = idealSpeed(-c1, -D4);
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
// PASS 3: csEvalAliases — Direct GPU Evaluation -> VRAM GpuVertex[]
// =============================================================================

inline uint cellEdgeSrv(StructuredBuffer<uint4> cellDefs, uint ci, uint k) {
    uint4 d0 = cellDefs[ci * 2u];
    uint4 d1 = cellDefs[ci * 2u + 1u];
    if (k == 0u) return d0.z;
    if (k == 1u) return d0.w;
    if (k == 2u) return d1.x;
    if (k == 3u) return d1.y;
    return d1.z;
}

inline float3 evalQuadRibbonDir(StructuredBuffer<float4> edgeTables, StructuredBuffer<uint4> cellDefs,
                                StructuredBuffer<float4> cellPackets, uint ci, uint base,
                                uint sideA, uint sideB, bool flipAxis, float pArc, float s) {
    float p = flipAxis ? (1.0f - saturate(pArc)) : saturate(pArc);
    float3 pts[2];
    float3 dirs[2];
    float  taus[2];
    for (uint end = 0u; end < 2u; ++end) {
        uint side  = (end == 1u) ? sideB : sideA;
        float qArc = (end == 1u) ? (1.0f - p) : p;
        uint pack  = cellEdgeSrv(cellDefs, ci, side);
        float tE   = arcToBezSrv(edgeTables, pack, qArc);
        float3 cp[4];
        loadEdgePtsSrv(edgeTables, pack, cp);
        pts[end] = bezEval(cp[0], cp[1], cp[2], cp[3], tE);
        uint sb = base + 1u + side * 4u;
        CrossSample c = evalCrossSrv(edgeTables, pack, cellPackets[sb + 0u], cellPackets[sb + 1u], cellPackets[sb + 2u], tE);
        dirs[end] = c.d;
        taus[end] = lerp(cellPackets[sb + 2u].w, cellPackets[sb + 3u].x, c.f);
    }
    float3 chord = pts[1] - pts[0];
    float mA = taus[0] * idealSpeed(chord, dirs[0]);
    float mB = taus[1] * idealSpeed(-chord, dirs[1]);
    return hermiteEval(pts[0], pts[1], dirs[0] * mA, -dirs[1] * mB, s);
}

// WGSL select has the condition last. These overloads keep both scalar
// and component-wise selections explicit in the generated Slang code.
inline uint wgChoose(uint a, uint b, bool c) { return c ? b : a; }
inline float wgChoose(float a, float b, bool c) { return c ? b : a; }
inline float2 wgChoose(float2 a, float2 b, bool2 c) {
    return float2(c.x ? b.x : a.x, c.y ? b.y : a.y);
}
#include "frame_grid.slang"

inline float3 evalEdgeExactSrv(StructuredBuffer<float4> edgeTables, uint pack, float sArc) {
#include "frame_edge_exact.slang"
}

inline float3 evalQuadPos(StructuredBuffer<float4> edgeTables, StructuredBuffer<uint4> cellDefs,
                          StructuredBuffer<float4> cellPackets, uint ci, uint base, float u, float v) {
    if (v <= 1e-6f || u >= 1.0f - 1e-6f || v >= 1.0f - 1e-6f || u <= 1e-6f) {
        uint side = 0u; float sArc = u;
        if (v <= 1e-6f)            { side = 0u; sArc = u; }
        else if (u >= 1.0f - 1e-6f){ side = 1u; sArc = v; }
        else if (v >= 1.0f - 1e-6f){ side = 2u; sArc = 1.0f - u; }
        else                       { side = 3u; sArc = 1.0f - v; }
        return evalEdgeExactSrv(edgeTables, cellEdgeSrv(cellDefs, ci, side), sArc);
    }
    float4 hdr = cellPackets[base + 0u];
    uint mode = uint(hdr.y + 0.5f);
    if (mode == 1u) {
        uint pack0 = cellEdgeSrv(cellDefs, ci, 0u);
        uint pack1 = cellEdgeSrv(cellDefs, ci, 1u);
        float3 e0[4], e1[4];
        loadEdgePtsSrv(edgeTables, pack0, e0);
        loadEdgePtsSrv(edgeTables, pack1, e1);
        return bezEval(e0[0], e0[1], e0[2], e0[3], arcToBezSrv(edgeTables, pack0, u))
             + (bezEval(e1[0], e1[1], e1[2], e1[3], arcToBezSrv(edgeTables, pack1, v))
             - cellPackets[base + 1u].xyz);
    }
#include "frame_quad.slang"
    if (mode == 2u) {
        uint rb   = uint(hdr.z + 0.5f);
        float w1  = cellPackets[base + 1u].x;
        float w2  = cellPackets[base + 1u].y;
        float sArc = (rb == 1u) ? v : u;
        float yArc = (rb == 1u) ? (1.0f - u) : v;
        uint packA = cellEdgeSrv(cellDefs, ci, rb);
        uint packB = cellEdgeSrv(cellDefs, ci, rb + 2u);
        float3 eA[4], eB[4];
        loadEdgePtsSrv(edgeTables, packA, eA);
        loadEdgePtsSrv(edgeTables, packB, eB);
        float3 A = bezEval(eA[0], eA[1], eA[2], eA[3], arcToBezSrv(edgeTables, packA, sArc));
        float3 B = bezEval(eB[0], eB[1], eB[2], eB[3], arcToBezSrv(edgeTables, packB, 1.0f - sArc));
        float ym = 1.0f - yArc;
        float sc = 3.0f * ym * ym * yArc * w1 + 3.0f * ym * yArc * yArc * w2 + yArc * yArc * yArc;
        return A + (B - A) * sc;
    }
    float3 rV = evalQuadRibbonDir(edgeTables, cellDefs, cellPackets, ci, base, 0u, 2u, false, u, v);
    float3 rU = evalQuadRibbonDir(edgeTables, cellDefs, cellPackets, ci, base, 3u, 1u, true,  v, u);
    float du = hdr.z * u * (1.0f - u);
    float dv = hdr.w * v * (1.0f - v);
    float wv = (du * du) / max(du * du + dv * dv, 1e-24f);
    return rU + (rV - rU) * wv;
}

inline float3 evalTriRibbon(StructuredBuffer<float4> edgeTables, StructuredBuffer<uint4> cellDefs,
                            StructuredBuffer<float4> cellPackets, uint ci, uint base, uint k, float sArc, float h, bool useWarp) {
    uint pack = cellEdgeSrv(cellDefs, ci, k);
    float s = arcToBezSrv(edgeTables, pack, sArc);
    float3 e[4];
    loadEdgePtsSrv(edgeTables, pack, e);
    float3 A = bezEval(e[0], e[1], e[2], e[3], s);
    uint sb = base + 1u + k * 6u;
    float3 oppV = cellPackets[sb + 5u].xyz;
    float3 chord = oppV - A;
    CrossSample c = evalCrossSrv(edgeTables, pack, cellPackets[sb + 0u], cellPackets[sb + 1u], cellPackets[sb + 2u], s);
    float tau = lerp(cellPackets[sb + 2u].w, cellPackets[sb + 3u].w, c.f);
    float mA  = tau * idealSpeed(chord, c.d);
    float3 arr0 = cellPackets[sb + 3u].xyz;
    float3 arr1 = cellPackets[sb + 4u].xyz;
    float3 oppMid = oppV - bezEval(e[0], e[1], e[2], e[3], 0.5f);
    float3 arrDir = slerpDir(arr0, arr1, c.f, oppMid);
    float atau = lerp(cellPackets[sb + 4u].w, cellPackets[sb + 5u].w, c.f);
    float mB   = atau * idealSpeed(-chord, -arrDir);
    float hw   = useWarp ? (h + s * (1.0f - s) * h * (1.0f - h)) : h;
    return hermiteEval(A, oppV, c.d * mA, arrDir * mB, hw);
}

inline float3 evalTriPos(StructuredBuffer<float4> edgeTables, StructuredBuffer<uint4> cellDefs,
                         StructuredBuffer<float4> cellPackets, uint ci, uint base, float w1, float w2) {
    float b[3] = {max(0.0f, 1.0f - w1 - w2), max(0.0f, w1), max(0.0f, w2)};
    if (b[2] <= 1e-6f || b[0] <= 1e-6f || b[1] <= 1e-6f) {
        uint side = (b[2] <= 1e-6f) ? 0u : ((b[0] <= 1e-6f) ? 1u : 2u);
        float bA = b[side], bB = b[(side + 1u) % 3u];
        return evalEdgeCanonicalArcSrv(edgeTables, cellEdgeSrv(cellDefs, ci, side), bB / max(bA + bB, 1e-12f));
    }
    float4 hdr = cellPackets[base + 0u];
    int apexIdx = int(round(hdr.y));
    float apexBlend = hdr.z;
    bool pureApex = (apexIdx >= 0) && (apexBlend >= 1.0f - 1e-5f);
    bool hasApex  = (apexIdx >= 0) && (apexBlend > 1e-5f);
    uint nIter    = pureApex ? 1u : (hasApex ? 4u : 3u);
    float3 refP = float3(0, 0, 0);
    bool hasRef = false;
    float3 acc  = float3(0, 0, 0);
    float sumW  = 0.0f;
    float3 rApex = float3(0, 0, 0);
    for (uint it = 0u; it < nIter; ++it) {
        bool isApexStep = pureApex || (it == 3u);
        uint k = isApexStep ? ((uint(max(apexIdx, 0)) + 1u) % 3u) : it;
        float bA = b[k], bB = b[(k + 1u) % 3u], bH = b[(k + 2u) % 3u];
        float3 r = evalTriRibbon(edgeTables, cellDefs, cellPackets, ci, base, k, bB / max(bA + bB, 1e-12f), bH, !isApexStep);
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

inline float3 evalDigonPos(StructuredBuffer<float4> edgeTables, StructuredBuffer<uint4> cellDefs,
                           StructuredBuffer<float4> cellPackets, uint ci, uint base, float u, float v) {
    uint pack0 = cellEdgeSrv(cellDefs, ci, 0u);
    uint pack1 = cellEdgeSrv(cellDefs, ci, 1u);
    if (u <= 1e-6f) return evalEdgeCanonicalArcSrv(edgeTables, pack0, 0.0f);
    if (u >= 1.0f - 1e-6f) return evalEdgeCanonicalArcSrv(edgeTables, pack0, 1.0f);
    if (v <= 1e-6f) return evalEdgeCanonicalArcSrv(edgeTables, pack0, u);
    if (v >= 1.0f - 1e-6f) return evalEdgeCanonicalArcSrv(edgeTables, pack1, 1.0f - u);
    float3 e0[4], e1[4];
    loadEdgePtsSrv(edgeTables, pack0, e0);
    float t0 = arcToBezSrv(edgeTables, pack0, u);
    float3 A = bezEval(e0[0], e0[1], e0[2], e0[3], t0);
    loadEdgePtsSrv(edgeTables, pack1, e1);
    float t1 = arcToBezSrv(edgeTables, pack1, 1.0f - u);
    float3 B = bezEval(e1[0], e1[1], e1[2], e1[3], t1);
    float3 chord = B - A;
    float3 dirs[2];
    for (uint side = 0u; side < 2u; ++side) {
        uint pk  = (side == 1u) ? pack1 : pack0;
        float ts = (side == 1u) ? t1 : t0;
        uint sb  = base + 1u + side * 4u;
        CrossSample c = evalCrossSrv(edgeTables, pk, cellPackets[sb], cellPackets[sb + 1u], cellPackets[sb + 2u], ts);
        float3 ch = (side == 1u) ? -chord : chord;
        float cT = dot(ch, c.T);
        float cR = max(0.0f, dot(ch, c.R));
        float mL = sqrt(cT * cT + cR * cR);
        dirs[side] = (mL > 1e-6f) ? (c.T * (cT / mL) + c.R * (cR / mL)) : c.R;
    }
    float spd0 = idealSpeed(chord, dirs[0]);
    float spd1 = idealSpeed(-chord, dirs[1]);
    return hermiteEval(A, B, dirs[0] * spd0, -dirs[1] * spd1, v);
}

inline float3 lagrange5(float3 P0, float3 P1, float3 P2, float3 P3, float3 P4, float s) {
    float x  = 4.0f * s;
    float w1 = -x * (x - 2.0f) * (x - 3.0f) * (x - 4.0f) * (1.0f / 6.0f);
    float w2 =  x * (x - 1.0f) * (x - 3.0f) * (x - 4.0f) * 0.25f;
    float w3 = -x * (x - 1.0f) * (x - 2.0f) * (x - 4.0f) * (1.0f / 6.0f);
    float w4 =  x * (x - 1.0f) * (x - 2.0f) * (x - 3.0f) * (1.0f / 24.0f);
    return P0 + (P1 - P0) * w1 + (P2 - P0) * w2 + (P3 - P0) * w3 + (P4 - P0) * w4;
}

inline float3 evalPentPos(StructuredBuffer<float4> edgeTables, StructuredBuffer<uint4> cellDefs,
                          StructuredBuffer<float4> cellPackets, uint ci, uint base, float x, float y) {
    const float VX[5] = {0.0f, 0.951056516f, 0.587785252f, -0.587785252f, -0.951056516f};
    const float VY[5] = {-1.0f, -0.309016994f, 0.809016994f, 0.809016994f, -0.309016994f};
    const float scaleL = 1.051462224f;
    const float alphaH = 2.472135955f;
    float d[5];
    float minD = 1e9f;
    uint minK = 0u;
    for (uint i = 0u; i < 5u; ++i) {
        uint j = (i + 1u) % 5u;
        float ax = VX[i], ay = VY[i], bx = VX[j], by = VY[j];
        d[i] = abs(((ay - by) * x + (bx - ax) * y + (ax * by - bx * ay)) * scaleL);
        if (d[i] < minD) { minD = d[i]; minK = i; }
    }
    if (minD < 1e-5f) {
        float dp = d[(minK + 4u) % 5u];
        float dn = d[(minK + 1u) % 5u];
        return evalEdgeCanonicalArcSrv(edgeTables, cellEdgeSrv(cellDefs, ci, minK), dp / max(dp + dn, 1e-12f));
    }
    float3 refP = float3(0, 0, 0);
    float sumW = 0.0f;
    float3 acc = float3(0, 0, 0);
    for (uint k = 0u; k < 5u; ++k) {
        float w = 1.0f;
        for (uint j = 0u; j < 5u; ++j) if (j != k) w *= d[j] * d[j];
        uint prev = (k + 4u) % 5u, next = (k + 1u) % 5u;
        uint opp0Idx = (k + 3u) % 5u, opp1Idx = (k + 2u) % 5u;
        float u = d[prev] / max(d[prev] + d[next], 1e-12f);
        float d2 = d[opp1Idx], d3 = d[opp0Idx];
        float h = d[k] / max(d[k] + alphaH * (d2 * d3) / max(d2 + d3, 1e-12f), 1e-12f);
        uint pack = cellEdgeSrv(cellDefs, ci, k);
        float s = arcToBezSrv(edgeTables, pack, u);
        float3 eCur[4], opp0[4], opp1[4], ePrev[4], eNext[4];
        loadEdgePtsSrv(edgeTables, pack, eCur);
        float3 A = bezEval(eCur[0], eCur[1], eCur[2], eCur[3], s);
        loadEdgePtsSrv(edgeTables, cellEdgeSrv(cellDefs, ci, opp0Idx), opp0);
        loadEdgePtsSrv(edgeTables, cellEdgeSrv(cellDefs, ci, opp1Idx), opp1);
        float3 B = lagrange5(
            opp0[3],
            bezEval(opp0[0], opp0[1], opp0[2], opp0[3], 0.5f),
            opp0[0],
            bezEval(opp1[0], opp1[1], opp1[2], opp1[3], 0.5f),
            opp1[0],
            u);
        float3 chord = B - A;
        uint sb = base + 1u + k * 6u;
        CrossSample c = evalCrossSrv(edgeTables, pack, cellPackets[sb + 0u], cellPackets[sb + 1u], cellPackets[sb + 2u], s);
        float tau = lerp(cellPackets[sb + 2u].w, cellPackets[sb + 3u].w, c.f);
        float mA  = tau * idealSpeed(chord, c.d);
        loadEdgePtsSrv(edgeTables, cellEdgeSrv(cellDefs, ci, prev), ePrev);
        loadEdgePtsSrv(edgeTables, cellEdgeSrv(cellDefs, ci, next), eNext);
        float3 D0 = -bezTangent(ePrev[0], ePrev[1], ePrev[2], ePrev[3], 0.0f);
        float3 D4 =  bezTangent(eNext[0], eNext[1], eNext[2], eNext[3], 1.0f);
        float3 D1 = cellPackets[sb + 3u].xyz;
        float3 D2 = cellPackets[sb + 4u].xyz;
        float3 D3 = cellPackets[sb + 5u].xyz;
        float3 arrDir = safeUnit(lagrange5(D0, D1, D2, D3, D4, c.f));
        float atau = lerp(cellPackets[sb + 4u].w, cellPackets[sb + 5u].w, c.f);
        float mB   = atau * idealSpeed(-chord, -arrDir);
        float3 rP  = hermiteEval(A, B, c.d * mA, arrDir * mB, h);
        if (k == 0u) refP = rP;
        acc += (rP - refP) * w;
        sumW += w;
    }
    return refP + acc / max(sumW, 1e-24f);
}

inline float3 evalCellPos(StructuredBuffer<float4> edgeTables, StructuredBuffer<uint4> cellDefs,
                          StructuredBuffer<float4> cellPackets, uint sides, uint ci, uint base, float u, float v) {
    if (sides == 4u) return evalQuadPos(edgeTables, cellDefs, cellPackets, ci, base, u, v);
    if (sides == 3u) return evalTriPos(edgeTables, cellDefs, cellPackets, ci, base, u, v);
    if (sides == 5u) return evalPentPos(edgeTables, cellDefs, cellPackets, ci, base, u, v);
    return evalDigonPos(edgeTables, cellDefs, cellPackets, ci, base, u, v);
}

[shader("compute")]
[numthreads(128, 1, 1)]
void csEvalAliases(uint3 dtid : SV_DispatchThreadID) {
    uint i = dtid.x;
    if (i >= gPush.aliasCount) return;

    StructuredBuffer<float4>      edgeTables  = ResourceDescriptorHeap[gPush.edgeTablesBuf];
    StructuredBuffer<uint4>       cellDefs    = ResourceDescriptorHeap[gPush.cellDefsSrv];
    StructuredBuffer<float4>      cellPackets = ResourceDescriptorHeap[gPush.cellPacketsBuf];
    StructuredBuffer<uint4>       aliasTasks  = ResourceDescriptorHeap[gPush.aliasTasksSrv];
    StructuredBuffer<float4>      aliasMeta   = ResourceDescriptorHeap[gPush.aliasMetaSrv];
    RWStructuredBuffer<GpuVertex> outVerts    = ResourceDescriptorHeap[gPush.outVerticesUav];

    uint4 task = aliasTasks[i];
    uint  ci   = task.x & 0x7FFFFFFFu;
    // DX12 stores one GPU vertex per shading alias. task.y is the shared PWA position ID.
    float u    = asfloat(task.z);
    float v    = asfloat(task.w);
    uint4 def0 = cellDefs[ci * 2u];
    uint sides = def0.x;
    uint base  = ci * CELL_STRIDE;

    float3 pos  = float3(0, 0, 0);
    float3 norm = float3(0, 1, 0);

    if (sides == 6u) {
        norm = cellPackets[base + 0u].xyz;
        pos = evalEdgeCanonicalArcSrv(edgeTables, task.w, u);
    } else {
        float2 graded = gradePatchGrid(edgeTables, aliasTasks, cellDefs, ci, def0, u, v);
        u = graded.x;
        v = graded.y;
        float4 hdr     = cellPackets[base + 0u];
        float flipSign = hdr.x;
        bool needFD    = false;
        float hu = 2e-3f, hv = 2e-3f;
        bool useCross  = false;
        uint cPack = 0u, cSb = 0u;
        float cArc = 0.0f;
        float3 analyticN = float3(0, 0, 0);

        if (sides == 4u) {
            uint mode = uint(hdr.y + 0.5f);
            if (mode == 1u) {
                uint pack0 = cellEdgeSrv(cellDefs, ci, 0u);
                uint pack1 = cellEdgeSrv(cellDefs, ci, 1u);
                float3 e0[4], e1[4];
                loadEdgePtsSrv(edgeTables, pack0, e0);
                loadEdgePtsSrv(edgeTables, pack1, e1);
                analyticN = cross(bezTangent(e0[0], e0[1], e0[2], e0[3], arcToBezSrv(edgeTables, pack0, u)),
                                  bezTangent(e1[0], e1[1], e1[2], e1[3], arcToBezSrv(edgeTables, pack1, v)));
            } else if (mode == 2u) {
                uint rb   = uint(hdr.z + 0.5f);
                float w1  = cellPackets[base + 1u].x;
                float w2  = cellPackets[base + 1u].y;
                float sArc = (rb == 1u) ? v : u;
                float yArc = (rb == 1u) ? (1.0f - u) : v;
                uint packA = cellEdgeSrv(cellDefs, ci, rb);
                uint packB = cellEdgeSrv(cellDefs, ci, rb + 2u);
                float3 eA[4], eB[4];
                loadEdgePtsSrv(edgeTables, packA, eA);
                loadEdgePtsSrv(edgeTables, packB, eB);
                float tA = arcToBezSrv(edgeTables, packA, sArc);
                float tB = arcToBezSrv(edgeTables, packB, 1.0f - sArc);
                float3 A  = bezEval(eA[0], eA[1], eA[2], eA[3], tA);
                float3 B  = bezEval(eB[0], eB[1], eB[2], eB[3], tB);
                float3 dA =  bezTangent(eA[0], eA[1], eA[2], eA[3], tA) * edgeLenSrv(edgeTables, packA);
                float3 dB = -bezTangent(eB[0], eB[1], eB[2], eB[3], tB) * edgeLenSrv(edgeTables, packB);
                float ym  = 1.0f - yArc;
                float sc  = 3.0f * ym * ym * yArc * w1 + 3.0f * ym * yArc * yArc * w2 + yArc * yArc * yArc;
                float3 ds = lerp(dA, dB, sc);
                float3 dy = B - A;
                analyticN = (rb == 1u) ? cross(dy, -ds) : cross(ds, dy);
            } else if (mode >= 3u) {
                // These packets contain an axis or a grid marker, no RMF cross field.
                needFD = true;
            } else if (v <= 1e-5f)       { useCross = true; cPack = cellEdgeSrv(cellDefs, ci, 0u); cSb = base + 1u;  cArc = u; }
            else if (u >= 1.0f - 1e-5f)  { useCross = true; cPack = cellEdgeSrv(cellDefs, ci, 1u); cSb = base + 5u;  cArc = v; }
            else if (v >= 1.0f - 1e-5f)  { useCross = true; cPack = cellEdgeSrv(cellDefs, ci, 2u); cSb = base + 9u;  cArc = 1.0f - u; }
            else if (u <= 1e-5f)         { useCross = true; cPack = cellEdgeSrv(cellDefs, ci, 3u); cSb = base + 13u; cArc = 1.0f - v; }
            else { needFD = true; hu = min(2e-3f, 0.25f * min(u, 1.0f - u)); hv = min(2e-3f, 0.25f * min(v, 1.0f - v)); }
        } else if (sides == 3u) {
            float b0 = max(0.0f, 1.0f - u - v), b1 = max(0.0f, u), b2 = max(0.0f, v);
            if (b2 <= 1e-5f)      { useCross = true; cPack = cellEdgeSrv(cellDefs, ci, 0u); cSb = base + 1u;  cArc = b1 / max(b0 + b1, 1e-12f); }
            else if (b0 <= 1e-5f) { useCross = true; cPack = cellEdgeSrv(cellDefs, ci, 1u); cSb = base + 7u;  cArc = b2 / max(b1 + b2, 1e-12f); }
            else if (b1 <= 1e-5f) { useCross = true; cPack = cellEdgeSrv(cellDefs, ci, 2u); cSb = base + 13u; cArc = b0 / max(b2 + b0, 1e-12f); }
            else { needFD = true; float h = min(2e-3f, 0.25f * min(b0, min(b1, b2))); hu = h; hv = h; }
        } else if (sides == 2u) {
            uint pack0 = cellEdgeSrv(cellDefs, ci, 0u);
            uint pack1 = cellEdgeSrv(cellDefs, ci, 1u);
            if (u <= 1e-5f || u >= 1.0f - 1e-5f) {
                bool atEnd = u >= 1.0f - 1e-5f;
                float3 e0[4], e1[4];
                loadEdgePtsSrv(edgeTables, pack0, e0);
                loadEdgePtsSrv(edgeTables, pack1, e1);
                analyticN = atEnd
                    ? cross(bezTangent(e0[0], e0[1], e0[2], e0[3], 1.0f),  bezTangent(e1[0], e1[1], e1[2], e1[3], 0.0f))
                    : cross(bezTangent(e0[0], e0[1], e0[2], e0[3], 0.0f), -bezTangent(e1[0], e1[1], e1[2], e1[3], 1.0f));
                if (dot(analyticN, analyticN) < 1e-10f) { useCross = true; cPack = pack0; cSb = base + 1u; cArc = atEnd ? 1.0f : 0.0f; }
            } else if (v <= 1e-5f)      { useCross = true; cPack = pack0; cSb = base + 1u; cArc = u; }
            else if (v >= 1.0f - 1e-5f) { useCross = true; cPack = pack1; cSb = base + 5u; cArc = 1.0f - u; }
            else { needFD = true; hu = min(2e-3f, 0.25f * min(u, 1.0f - u)); hv = min(2e-3f, 0.25f * min(v, 1.0f - v)); }
        } else {
            const float VX[5] = {0.0f, 0.951056516f, 0.587785252f, -0.587785252f, -0.951056516f};
            const float VY[5] = {-1.0f, -0.309016994f, 0.809016994f, 0.809016994f, -0.309016994f};
            const float scaleL = 1.051462224f;
            float d[5]; float minD = 1e9f; uint minK = 0u;
            for (uint k = 0u; k < 5u; ++k) {
                uint j = (k + 1u) % 5u;
                float ax = VX[k], ay = VY[k], bx = VX[j], by = VY[j];
                d[k] = abs(((ay - by) * u + (bx - ax) * v + (ax * by - bx * ay)) * scaleL);
                if (d[k] < minD) { minD = d[k]; minK = k; }
            }
            if (minD <= 1e-4f) {
                float dp = d[(minK + 4u) % 5u], dn = d[(minK + 1u) % 5u];
                useCross = true; cPack = cellEdgeSrv(cellDefs, ci, minK); cSb = base + 1u + minK * 6u;
                cArc = dp / max(dp + dn, 1e-12f);
            } else {
                needFD = true; float h = min(2e-3f, 0.25f * minD); hu = h; hv = h;
            }
        }

        uint nPts = needFD ? 5u : 1u;
        const float ox[5] = {0.0f, hu, -hu, 0.0f, 0.0f};
        const float oy[5] = {0.0f, 0.0f, 0.0f, hv, -hv};
        float3 pts[5];
        for (uint si = 0u; si < nPts; ++si) {
            pts[si] = evalCellPos(edgeTables, cellDefs, cellPackets, sides, ci, base, u + ox[si], v + oy[si]);
        }
        pos = pts[0];
        float3 rawN = analyticN;
        if (useCross) {
            CrossSample c = evalCrossSrv(edgeTables, cPack, cellPackets[cSb], cellPackets[cSb + 1u], cellPackets[cSb + 2u],
                                         arcToBezSrv(edgeTables, cPack, cArc));
            rawN = cross(c.T, c.R);
        } else if (needFD) {
            rawN = cross(pts[1] - pts[2], pts[3] - pts[4]);
        }
        norm = safeNorm(rawN) * flipSign;
    }

    float4 meta = aliasMeta[i];
    GpuVertex gv;
    gv.pos       = pos * gPush.posScale;
    gv.octNormal = framePackOctNormal16(norm);
    gv.uv        = meta.xy;
    gv.edgeFlags = asuint(meta.z);
    gv.pad       = 0u;
    outVerts[i] = gv;
}

// =============================================================================
// SYNC-009: Single-Pass Organic SplinePatch Compute Shader (csOrganicEval)
// Exact 1:1 mirror of index.html organicEval:
// - 16-point Ferguson zero-twist bicubic Bezier quad (analytic dP/du x dP/dv)
// - 10-point Farin cubic Bezier triangle (analytic derivatives)
// - Ruled Bezier digon (exact partials + pole normals)
// - Charrot-Gregory 5-sided organic patch
// - 3-point flat cap
// Reads cageVerts/cageEdges directly in ONE pass (no csPrepEdges/csPrepCells!).
// =============================================================================

struct OrgSample {
    float3 pos;
    float3 norm;
};

inline void loadCageEdgePtsOrg(StructuredBuffer<float4> cageVerts, StructuredBuffer<float4> cageEdges,
                               uint packed, out float3 outPts[4]) {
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
    if (rev) {
        outPts[0] = p3; outPts[1] = p2; outPts[2] = p1; outPts[3] = p0;
    } else {
        outPts[0] = p0; outPts[1] = p1; outPts[2] = p2; outPts[3] = p3;
    }
}

inline float3 evalEdgeCanonicalOrg(StructuredBuffer<float4> cageVerts, StructuredBuffer<float4> cageEdges,
                                   uint packed, float tIn) {
    uint ei = packed >> 1u;
    bool rev = (packed & 1u) != 0u;
    float4 e0 = cageEdges[ei * 2u];
    float4 e1 = cageEdges[ei * 2u + 1u];
    float3 p0 = cageVerts[asuint(e0.w)].xyz;
    float3 p3 = cageVerts[asuint(e1.w)].xyz;
    float tEdge = rev ? (1.0f - saturate(tIn)) : saturate(tIn);
    if (tEdge <= 1e-6f) return p0;
    if (tEdge >= 1.0f - 1e-6f) return p3;
    tEdge = round(tEdge * 16384.0f) * (1.0f / 16384.0f);
    float3 ha = e0.xyz;
    float3 hb = e1.xyz;
    float ch = length(p3 - p0);
    bool straight = (ch > 1e-12f && length(ha) <= 1e-6f * ch && length(hb) <= 1e-6f * ch);
    float3 p1 = straight ? lerp(p0, p3, 1.0f / 3.0f) : (p0 + ha);
    float3 p2 = straight ? lerp(p0, p3, 2.0f / 3.0f) : (p3 + hb);
    return bezEval(p0, p1, p2, p3, tEdge);
}

struct OrgEdgeCD {
    float3 d0;
    float3 d1;
};

inline void orgShiftEdge(const float3 c[4], float3 refP, out float3 outPts[4]) {
    outPts[0] = c[0] - refP;
    outPts[1] = c[1] - refP;
    outPts[2] = c[2] - refP;
    outPts[3] = c[3] - refP;
}

inline float3 orgLoadB0(const float3 cPrev[4], const float3 cCur[4]) {
    float3 p0 = cCur[0];
    float3 raw = cPrev[2] - p0;
    float3 ch = cPrev[0] - p0;
    return length(raw) > 1e-6f * max(1e-12f, length(ch)) ? raw : (ch * (1.0f / 3.0f));
}

inline float3 orgLoadB3(const float3 cCur[4], const float3 cNext[4]) {
    float3 p3 = cCur[3];
    float3 raw = cNext[1] - p3;
    float3 ch = cNext[3] - p3;
    return length(raw) > 1e-6f * max(1e-12f, length(ch)) ? raw : (ch * (1.0f / 3.0f));
}

inline OrgEdgeCD orgEdgeCDQuad(const float3 cPrev[4], const float3 cCur[4], const float3 cNext[4], const float3 cOpp[4]) {
    float3 p0 = cCur[0], p1 = cCur[1], p2 = cCur[2], p3 = cCur[3];
    float ch = max(1e-12f, length(p3 - p0));
    float3 a0 = p1 - p0, a1 = p2 - p1, a3 = p3 - p2;
    float3 t0Fallback = length(p2 - p0) > 1e-6f * ch ? (p2 - p0) : (p3 - p0);
    float3 t3Fallback = length(p3 - p1) > 1e-6f * ch ? (p3 - p1) : (p3 - p0);
    float3 T0 = safeUnit(length(a0) > 1e-6f * ch ? a0 : t0Fallback);
    float3 T3 = safeUnit(length(a3) > 1e-6f * ch ? a3 : t3Fallback);

    float3 b0 = orgLoadB0(cPrev, cCur);
    float3 b3 = orgLoadB3(cCur, cNext);

    float3 g0Raw = b0 - T0 * dot(b0, T0);
    float h0 = length(g0Raw);
    float3 g0 = h0 > 1e-7f * max(1.0f, ch) ? (g0Raw / max(h0, 1e-20f)) : float3(0, 0, 0);
    float3 g3Raw = b3 - T3 * dot(b3, T3);
    float h3 = length(g3Raw);
    float3 g3 = h3 > 1e-7f * max(1.0f, ch) ? (g3Raw / max(h3, 1e-20f)) : float3(0, 0, 0);

    float a0Len = length(a0), a3Len = length(a3);
    bool hasA0 = a0Len > 1e-6f * max(1.0f, ch);
    bool hasA3 = a3Len > 1e-6f * max(1.0f, ch);
    float k0 = hasA0 ? (dot(b0, T0) / max(a0Len, 1e-20f)) : 0.0f;
    float k3 = hasA3 ? (dot(b3, T3) / max(a3Len, 1e-20f)) : 0.0f;
    float3 res0 = hasA0 ? float3(0, 0, 0) : (T0 * dot(b0, T0));
    float3 res3 = hasA3 ? float3(0, 0, 0) : (T3 * dot(b3, T3));

    float hLin = 0.5f * (h0 + h3);
    float hm = hLin;
    if (h0 > 1e-7f * max(1.0f, ch) && h3 > 1e-7f * max(1.0f, ch)) {
        float3 ch0 = cOpp[3] - p0;
        float3 ch1 = cOpp[0] - p3;
        float3 chM = bezEval(cOpp[0], cOpp[1], cOpp[2], cOpp[3], 0.5f) - bezEval(p0, p1, p2, p3, 0.5f);
        float3 gMid = safeUnit(g0 + g3);
        if (length(gMid) > 0.5f) {
            float id0 = idealSpeed(ch0, safeUnit(b0)) * (1.0f / 3.0f);
            float id1 = idealSpeed(ch1, safeUnit(b3)) * (1.0f / 3.0f);
            float idM = idealSpeed(chM, gMid) * (1.0f / 3.0f);
            float tau0 = (id0 > 1e-6f) ? clamp(length(b0) / max(id0, 1e-12f), 0.1f, 2.5f) : 1.0f;
            float tau1 = (id1 > 1e-6f) ? clamp(length(b3) / max(id1, 1e-12f), 0.1f, 2.5f) : 1.0f;
            float hTarget = 0.5f * (tau0 + tau1) * idM;
            hm = clamp(2.0f * hTarget - hLin, 0.25f * hLin, 3.0f * max(h0, h3));
        }
    }

    OrgEdgeCD cd;
    cd.d0 = (a1 * (2.0f * k0) + a0 * k3 + g0 * (2.0f * hm) + g3 * h0 + res0 * 2.0f + res3) * (1.0f / 3.0f);
    cd.d1 = (a3 * k0 + a1 * (2.0f * k3) + g0 * h3 + g3 * (2.0f * hm) + res0 + res3 * 2.0f) * (1.0f / 3.0f);
    return cd;
}

inline OrgEdgeCD orgEdgeCD(const float3 cPrev[4], const float3 cCur[4], const float3 cNext[4]) {
    float3 p0 = cCur[0], p1 = cCur[1], p2 = cCur[2], p3 = cCur[3];
    float ch = max(1e-12f, length(p3 - p0));
    float3 a0 = p1 - p0, a1 = p2 - p1, a3 = p3 - p2;
    float3 t0Fallback = length(p2 - p0) > 1e-6f * ch ? (p2 - p0) : (p3 - p0);
    float3 t3Fallback = length(p3 - p1) > 1e-6f * ch ? (p3 - p1) : (p3 - p0);
    float3 T0 = safeUnit(length(a0) > 1e-6f * ch ? a0 : t0Fallback);
    float3 T3 = safeUnit(length(a3) > 1e-6f * ch ? a3 : t3Fallback);

    float3 b0 = orgLoadB0(cPrev, cCur);
    float3 b3 = orgLoadB3(cCur, cNext);

    float3 g0Raw = b0 - T0 * dot(b0, T0);
    float h0 = length(g0Raw);
    float3 g0 = h0 > 1e-7f * max(1.0f, ch) ? (g0Raw / max(h0, 1e-20f)) : float3(0, 0, 0);
    float3 g3Raw = b3 - T3 * dot(b3, T3);
    float h3 = length(g3Raw);
    float3 g3 = h3 > 1e-7f * max(1.0f, ch) ? (g3Raw / max(h3, 1e-20f)) : float3(0, 0, 0);

    float a0Len = length(a0), a3Len = length(a3);
    bool hasA0 = a0Len > 1e-6f * max(1.0f, ch);
    bool hasA3 = a3Len > 1e-6f * max(1.0f, ch);
    float k0 = hasA0 ? (dot(b0, T0) / max(a0Len, 1e-20f)) : 0.0f;
    float k3 = hasA3 ? (dot(b3, T3) / max(a3Len, 1e-20f)) : 0.0f;
    float3 res0 = hasA0 ? float3(0, 0, 0) : (T0 * dot(b0, T0));
    float3 res3 = hasA3 ? float3(0, 0, 0) : (T3 * dot(b3, T3));

    OrgEdgeCD cd;
    cd.d0 = (a1 * (2.0f * k0) + a0 * k3 + g0 * h0 + g3 * h0 + g0 * h3 + res0 * 2.0f + res3) * (1.0f / 3.0f);
    cd.d1 = (a3 * k0 + a1 * (2.0f * k3) + g3 * h0 + g0 * h3 + g3 * h3 + res0 + res3 * 2.0f) * (1.0f / 3.0f);
    return cd;
}

inline OrgSample evalOrgQuadGpu(StructuredBuffer<float4> cageVerts, StructuredBuffer<float4> cageEdges,
                                StructuredBuffer<uint4> cellDefs, uint ci, float uIn, float vIn) {
    float3 raw0[4], raw1[4], raw2[4], raw3[4];
    loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 0u), raw0);
    loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 1u), raw1);
    loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 2u), raw2);
    loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 3u), raw3);
    float3 refP = raw0[0];
    float3 c0[4], c1[4], c2[4], c3[4];
    orgShiftEdge(raw0, refP, c0);
    orgShiftEdge(raw1, refP, c1);
    orgShiftEdge(raw2, refP, c2);
    orgShiftEdge(raw3, refP, c3);

    OrgEdgeCD cd0 = orgEdgeCDQuad(c3, c0, c1, c2);
    OrgEdgeCD cd1 = orgEdgeCDQuad(c0, c1, c2, c3);
    OrgEdgeCD cd2 = orgEdgeCDQuad(c1, c2, c3, c0);
    OrgEdgeCD cd3 = orgEdgeCDQuad(c2, c3, c0, c1);

    float3 p00 = c0[0], p10 = c0[1], p20 = c0[2];
    float3 p30 = c1[0], p31 = c1[1], p32 = c1[2];
    float3 p33 = c2[0], p23 = c2[1], p13 = c2[2];
    float3 p03 = c3[0], p02 = c3[1], p01 = c3[2];

    float3 d10 = cd0.d0, d20 = cd0.d1;
    float3 d11 = cd1.d0, d21 = cd1.d1;
    float3 d12 = cd2.d0, d22 = cd2.d1;
    float3 d13 = cd3.d0, d23 = cd3.d1;

    float3 f11v = p10 + d10, f21v = p20 + d20;
    float3 f21u = p31 + d11, f22u = p32 + d21;
    float3 f22v = p23 + d12, f12v = p13 + d22;
    float3 f12u = p02 + d13, f11u = p01 + d23;

    float u = clamp(uIn, 0.0f, 1.0f);
    float v = clamp(vIn, 0.0f, 1.0f);
    float um = 1.0f - u, vm = 1.0f - v;
    float bu0 = um * um * um, bu1 = 3.0f * um * um * u, bu2 = 3.0f * um * u * u, bu3 = u * u * u;
    float bv0 = vm * vm * vm, bv1 = 3.0f * vm * vm * v, bv2 = 3.0f * vm * v * v, bv3 = v * v * v;
    float dbu0 = -3.0f * um * um, dbu1 = 3.0f * um * (1.0f - 3.0f * u), dbu2 = 3.0f * u * (2.0f - 3.0f * u), dbu3 = 3.0f * u * u;
    float dbv0 = -3.0f * vm * vm, dbv1 = 3.0f * vm * (1.0f - 3.0f * v), dbv2 = 3.0f * v * (2.0f - 3.0f * v), dbv3 = 3.0f * v * v;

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
    float3 pos = refP + row0 * bv0 + row1 * bv1 + row2 * bv2 + row3 * bv3;

    float3 du = float3(0, 0, 0), dv = float3(0, 0, 0);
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
        du = drow0u * bv0 + drow1u * bv1 + drow2u * bv2 + drow3u * bv3;
        dv = row0 * dbv0 + row1 * dbv1 + row2 * dbv2 + row3 * dbv3
           + (dq11v * bu1 + dq21v * bu2) * bv1 + (dq12v * bu1 + dq22v * bu2) * bv2;
    }
    if (v <= 1e-6f)            pos = evalEdgeCanonicalOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 0u), u);
    else if (u >= 1.0f - 1e-6f) pos = evalEdgeCanonicalOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 1u), v);
    else if (v >= 1.0f - 1e-6f) pos = evalEdgeCanonicalOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 2u), 1.0f - u);
    else if (u <= 1e-6f)       pos = evalEdgeCanonicalOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 3u), 1.0f - v);
    OrgSample res;
    res.pos  = pos;
    res.norm = safeNorm(cross(du, dv));
    return res;
}

inline float3 evalOrgTriPosRawGpu(const float3 c0[4], const float3 c1[4], const float3 c2[4],
                                  OrgEdgeCD cd0, OrgEdgeCD cd1, OrgEdgeCD cd2, float w1, float w2) {
    float w0 = max(0.0f, 1.0f - w1 - w2);
    float3 p300 = c0[0], p210 = c0[1], p120 = c0[2];
    float3 p030 = c1[0], p021 = c1[1], p012 = c1[2];
    float3 p003 = c2[0], p102 = c2[1], p201 = c2[2];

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

    float w02 = w0 * w0, w12 = w1 * w1, w22 = w2 * w2;
    return p300 * (w02 * w0) + p030 * (w12 * w1) + p003 * (w22 * w2)
         + (p210 * (w02 * w1) + p120 * (w0 * w12) + p021 * (w12 * w2)
          + p012 * (w1 * w22) + p102 * (w22 * w0) + p201 * (w2 * w02)) * 3.0f
         + C * (6.0f * w0 * w1 * w2);
}

inline OrgSample evalOrgTriGpu(StructuredBuffer<float4> cageVerts, StructuredBuffer<float4> cageEdges,
                               StructuredBuffer<uint4> cellDefs, uint ci, float w1In, float w2In) {
    float3 raw0[4], raw1[4], raw2[4];
    loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 0u), raw0);
    loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 1u), raw1);
    loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 2u), raw2);
    float3 refP = raw0[0];
    float3 c0[4], c1[4], c2[4];
    orgShiftEdge(raw0, refP, c0);
    orgShiftEdge(raw1, refP, c1);
    orgShiftEdge(raw2, refP, c2);
    OrgEdgeCD cd0 = orgEdgeCD(c2, c0, c1);
    OrgEdgeCD cd1 = orgEdgeCD(c0, c1, c2);
    OrgEdgeCD cd2 = orgEdgeCD(c1, c2, c0);

    float w1 = max(0.0f, w1In), w2 = max(0.0f, w2In), w0 = max(0.0f, 1.0f - w1 - w2);
    float3 pos = refP + evalOrgTriPosRawGpu(c0, c1, c2, cd0, cd1, cd2, w1, w2);

    float3 n = float3(0, 0, 0);
    if (w2 <= 1e-5f) {
        float3 tU = bezDeriv(c0[0], c0[1], c0[2], c1[0], w1);
        float3 tV = bezEval(orgLoadB0(c2, c0), cd0.d0, cd0.d1, orgLoadB3(c0, c1), w1) * 3.0f;
        n = cross(tU, tV);
    } else if (w0 <= 1e-5f) {
        float3 tU = bezDeriv(c1[0], c1[1], c1[2], c2[0], w2);
        float3 tV = bezEval(orgLoadB0(c0, c1), cd1.d0, cd1.d1, orgLoadB3(c1, c2), w2) * 3.0f;
        n = cross(tU, tV);
    } else if (w1 <= 1e-5f) {
        float3 tU = bezDeriv(c2[0], c2[1], c2[2], c0[0], w0);
        float3 tV = bezEval(orgLoadB0(c1, c2), cd2.d0, cd2.d1, orgLoadB3(c2, c0), w0) * 3.0f;
        n = cross(tU, tV);
    } else {
        float h = min(1e-3f, 0.25f * min(w0, min(w1, w2)));
        float3 du = evalOrgTriPosRawGpu(c0, c1, c2, cd0, cd1, cd2, w1 + h, w2)
                  - evalOrgTriPosRawGpu(c0, c1, c2, cd0, cd1, cd2, w1 - h, w2);
        float3 dv = evalOrgTriPosRawGpu(c0, c1, c2, cd0, cd1, cd2, w1, w2 + h)
                  - evalOrgTriPosRawGpu(c0, c1, c2, cd0, cd1, cd2, w1, w2 - h);
        n = cross(du, dv);
    }
    if (w2 <= 1e-6f)      pos = evalEdgeCanonicalOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 0u), w1 / max(w0 + w1, 1e-12f));
    else if (w0 <= 1e-6f) pos = evalEdgeCanonicalOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 1u), w2 / max(w1 + w2, 1e-12f));
    else if (w1 <= 1e-6f) pos = evalEdgeCanonicalOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 2u), w0 / max(w2 + w0, 1e-12f));

    OrgSample res;
    res.pos  = pos;
    res.norm = safeNorm(n);
    return res;
}

inline OrgSample evalOrgDigonGpu(StructuredBuffer<float4> cageVerts, StructuredBuffer<float4> cageEdges,
                                 StructuredBuffer<uint4> cellDefs, uint ci, float uIn, float vIn) {
    uint pack0 = cellEdgeSrv(cellDefs, ci, 0u);
    uint pack1 = cellEdgeSrv(cellDefs, ci, 1u);
    float3 e0[4], e1[4];
    loadCageEdgePtsOrg(cageVerts, cageEdges, pack0, e0);
    loadCageEdgePtsOrg(cageVerts, cageEdges, pack1, e1);
    float u = clamp(uIn, 0.0f, 1.0f), v = clamp(vIn, 0.0f, 1.0f);
    float3 A = bezEval(e0[0], e0[1], e0[2], e0[3], u);
    float3 B = bezEval(e1[0], e1[1], e1[2], e1[3], 1.0f - u);
    float3 rawN = float3(0, 0, 0);
    if (u <= 1e-5f) {
        rawN = cross(bezTangent(e0[0], e0[1], e0[2], e0[3], 0.0f), -bezTangent(e1[0], e1[1], e1[2], e1[3], 1.0f));
    } else if (u >= 1.0f - 1e-5f) {
        rawN = cross(bezTangent(e0[0], e0[1], e0[2], e0[3], 1.0f), bezTangent(e1[0], e1[1], e1[2], e1[3], 0.0f));
    } else {
        float3 dA = bezDeriv(e0[0], e0[1], e0[2], e0[3], u);
        float3 dB = -bezDeriv(e1[0], e1[1], e1[2], e1[3], 1.0f - u);
        rawN = cross(lerp(dA, dB, v), B - A);
    }
    float3 pos = A + (B - A) * v;
    if (u <= 1e-6f)            pos = evalEdgeCanonicalOrg(cageVerts, cageEdges, pack0, 0.0f);
    else if (u >= 1.0f - 1e-6f) pos = evalEdgeCanonicalOrg(cageVerts, cageEdges, pack0, 1.0f);
    else if (v <= 1e-6f)       pos = evalEdgeCanonicalOrg(cageVerts, cageEdges, pack0, u);
    else if (v >= 1.0f - 1e-6f) pos = evalEdgeCanonicalOrg(cageVerts, cageEdges, pack1, 1.0f - u);
    OrgSample res;
    res.pos  = pos;
    res.norm = safeNorm(rawN);
    return res;
}

inline float3 evalOrgPentPosGpu(StructuredBuffer<float4> cageVerts, StructuredBuffer<float4> cageEdges,
                                StructuredBuffer<uint4> cellDefs, uint ci, float x, float y, float3 refP) {
    const float VX[5] = {0.0f, 0.951056516f, 0.587785252f, -0.587785252f, -0.951056516f};
    const float VY[5] = {-1.0f, -0.309016994f, 0.809016994f, 0.809016994f, -0.309016994f};
    const float scaleL = 1.051462224f;
    const float alphaH = 2.472135955f;
    float d[5]; float minD = 1e9f; uint minK = 0u;
    for (uint i = 0u; i < 5u; ++i) {
        uint j = (i + 1u) % 5u;
        float ax = VX[i], ay = VY[i], bx = VX[j], by = VY[j];
        d[i] = abs(((ay - by) * x + (bx - ax) * y + (ax * by - bx * ay)) * scaleL);
        if (d[i] < minD) { minD = d[i]; minK = i; }
    }
    if (minD < 1e-5f) {
        float dp = d[(minK + 4u) % 5u], dn = d[(minK + 1u) % 5u];
        return evalEdgeCanonicalOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, minK), dp / max(dp + dn, 1e-12f));
    }
    float3 acc = float3(0, 0, 0);
    float sumW = 0.0f;
    for (uint k = 0u; k < 5u; ++k) {
        uint prev = (k + 4u) % 5u, next = (k + 1u) % 5u;
        uint opp0 = (k + 3u) % 5u, opp1 = (k + 2u) % 5u;
        float w = (d[next] * d[next]) * (d[opp1] * d[opp1]) * (d[opp0] * d[opp0]);
        float s = d[prev] / max(d[prev] + d[next], 1e-12f);
        float d2 = d[opp1], d3 = d[opp0];
        float h = d[k] / max(d[k] + alphaH * (d2 * d3) / max(d2 + d3, 1e-12f), 1e-12f);

        float3 rCur[4], rPrev[4], rNext[4], rOpp0[4], rOpp1[4];
        float3 eCur[4], ePrev[4], eNext[4], eOpp0[4], eOpp1[4];
        loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, k), rCur);
        loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, prev), rPrev);
        loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, next), rNext);
        loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, opp0), rOpp0);
        loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, opp1), rOpp1);
        orgShiftEdge(rCur, refP, eCur);
        orgShiftEdge(rPrev, refP, ePrev);
        orgShiftEdge(rNext, refP, eNext);
        orgShiftEdge(rOpp0, refP, eOpp0);
        orgShiftEdge(rOpp1, refP, eOpp1);
        OrgEdgeCD cd = orgEdgeCD(ePrev, eCur, eNext);

        float3 A = bezEval(eCur[0], eCur[1], eCur[2], eCur[3], s);
        float3 opP0 = eOpp0[3];
        float3 opP1 = bezEval(eOpp0[0], eOpp0[1], eOpp0[2], opP0, 0.5f);
        float3 opP2 = eOpp0[0];
        float3 opP3 = bezEval(eOpp1[0], eOpp1[1], eOpp1[2], opP2, 0.5f);
        float3 opP4 = eOpp1[0];
        float3 B = lagrange5(opP0, opP1, opP2, opP3, opP4, s);

        float3 chord = B - A;
        float3 rawDA = bezEval(orgLoadB0(ePrev, eCur), cd.d0, cd.d1, orgLoadB3(eCur, eNext), s) * 3.0f;
        float3 dirA = safeNorm(rawDA);
        float3 dA = dirA * idealSpeed(chord, dirA);

        float3 dB0 = safeNorm(ePrev[0] - ePrev[1]);
        float3 dB1 = safeNorm(eNext[3] - eNext[2]);
        float3 dirB = safeNorm(lerp(dB0, dB1, s));
        float3 dB = dirB * idealSpeed(-chord, -dirB);

        float3 Rk = hermiteEval(A, B, dA, dB, h);
        acc += Rk * w;
        sumW += w;
    }
    return refP + acc / max(sumW, 1e-24f);
}

inline OrgSample evalOrgPentGpu(StructuredBuffer<float4> cageVerts, StructuredBuffer<float4> cageEdges,
                                StructuredBuffer<uint4> cellDefs, uint ci, float x, float y) {
    const float VX[5] = {0.0f, 0.951056516f, 0.587785252f, -0.587785252f, -0.951056516f};
    const float VY[5] = {-1.0f, -0.309016994f, 0.809016994f, 0.809016994f, -0.309016994f};
    const float scaleL = 1.051462224f;
    float3 raw0[4];
    loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 0u), raw0);
    float3 refP = raw0[0];
    float d[5]; float minD = 1e9f; uint minK = 0u;
    for (uint i = 0u; i < 5u; ++i) {
        uint j = (i + 1u) % 5u;
        float ax = VX[i], ay = VY[i], bx = VX[j], by = VY[j];
        d[i] = abs(((ay - by) * x + (bx - ax) * y + (ax * by - bx * ay)) * scaleL);
        if (d[i] < minD) { minD = d[i]; minK = i; }
    }
    float3 pos = evalOrgPentPosGpu(cageVerts, cageEdges, cellDefs, ci, x, y, refP);
    float3 n = float3(0, 0, 0);
    if (minD <= 1e-4f) {
        uint k = minK, prev = (k + 4u) % 5u, next = (k + 1u) % 5u;
        float s = d[prev] / max(d[prev] + d[next], 1e-12f);
        float3 rCur[4], rPrev[4], rNext[4];
        float3 eCur[4], ePrev[4], eNext[4];
        loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, k), rCur);
        loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, prev), rPrev);
        loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, next), rNext);
        orgShiftEdge(rCur, refP, eCur);
        orgShiftEdge(rPrev, refP, ePrev);
        orgShiftEdge(rNext, refP, eNext);
        OrgEdgeCD cd = orgEdgeCD(ePrev, eCur, eNext);
        float3 tU = bezDeriv(eCur[0], eCur[1], eCur[2], eCur[3], s);
        float3 tV = bezEval(orgLoadB0(ePrev, eCur), cd.d0, cd.d1, orgLoadB3(eCur, eNext), s) * 3.0f;
        n = cross(tU, tV);
    } else {
        float h = min(2e-3f, 0.25f * minD);
        float3 du = evalOrgPentPosGpu(cageVerts, cageEdges, cellDefs, ci, x + h, y, refP)
                  - evalOrgPentPosGpu(cageVerts, cageEdges, cellDefs, ci, x - h, y, refP);
        float3 dv = evalOrgPentPosGpu(cageVerts, cageEdges, cellDefs, ci, x, y + h, refP)
                  - evalOrgPentPosGpu(cageVerts, cageEdges, cellDefs, ci, x, y - h, refP);
        n = cross(du, dv);
    }
    OrgSample res;
    res.pos  = pos;
    res.norm = safeNorm(n);
    return res;
}

[shader("compute")]
[numthreads(128, 1, 1)]
void csOrganicEval(uint3 dtid : SV_DispatchThreadID) {
    uint i = dtid.x;
    if (i >= gPush.aliasCount) return;

    StructuredBuffer<float4>      cageVerts  = ResourceDescriptorHeap[gPush.cageVertsSrv];
    StructuredBuffer<float4>      cageEdges  = ResourceDescriptorHeap[gPush.cageEdgesSrv];
    StructuredBuffer<uint4>       cellDefs   = ResourceDescriptorHeap[gPush.cellDefsSrv];
    StructuredBuffer<uint4>       aliasTasks = ResourceDescriptorHeap[gPush.aliasTasksSrv];
    StructuredBuffer<float4>      aliasMeta  = ResourceDescriptorHeap[gPush.aliasMetaSrv];
    RWStructuredBuffer<GpuVertex> outVerts   = ResourceDescriptorHeap[gPush.outVerticesUav];

    uint4 task = aliasTasks[i];
    uint  ci   = task.x & 0x7FFFFFFFu;
    uint  vid  = task.y;
    float u    = asfloat(task.z);
    float v    = asfloat(task.w);
    uint4 d0   = cellDefs[ci * 2u];
    uint4 d1   = cellDefs[ci * 2u + 1u];
    uint  sides = d0.x;
    float flipSign = ((d0.y & 1u) != 0u) ? -1.0f : 1.0f;

    float3 pos  = float3(0, 0, 0);
    float3 norm = float3(0, 1, 0);

    if (sides == 6u) {
        float3 eA[4], eB[4], eC[4], eP[4];
        loadCageEdgePtsOrg(cageVerts, cageEdges, d0.z, eA);
        loadCageEdgePtsOrg(cageVerts, cageEdges, d0.w, eB);
        loadCageEdgePtsOrg(cageVerts, cageEdges, d1.x, eC);
        float3 p0 = bezEval(eA[0], eA[1], eA[2], eA[3], float(d1.y) * (1.0f / 65535.0f));
        float3 p1 = bezEval(eB[0], eB[1], eB[2], eB[3], float(d1.z) * (1.0f / 65535.0f));
        float3 p2 = bezEval(eC[0], eC[1], eC[2], eC[3], float(d1.w) * (1.0f / 65535.0f));
        norm = safeNorm(cross(p1 - p0, p2 - p0)) * flipSign;
        pos = evalEdgeCanonicalOrg(cageVerts, cageEdges, task.w, u);
    } else {
        OrgSample s;
        if (sides == 4u)      s = evalOrgQuadGpu(cageVerts, cageEdges, cellDefs, ci, u, v);
        else if (sides == 3u) s = evalOrgTriGpu(cageVerts, cageEdges, cellDefs, ci, u, v);
        else if (sides == 5u) s = evalOrgPentGpu(cageVerts, cageEdges, cellDefs, ci, u, v);
        else                  s = evalOrgDigonGpu(cageVerts, cageEdges, cellDefs, ci, u, v);
        pos  = s.pos;
        norm = s.norm * flipSign;
    }

    float4 meta = aliasMeta[i];
    GpuVertex gv;
    gv.pos       = pos * gPush.posScale;
    gv.octNormal = framePackOctNormal16(norm);
    gv.uv        = meta.xy;
    gv.edgeFlags = asuint(meta.z);
    gv.pad       = 0u;
    outVerts[vid] = gv;
}
