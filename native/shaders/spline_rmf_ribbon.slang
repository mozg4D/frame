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
    } else if (l1 > 1e-5f) {
        float3 n1p = n1pRaw / l1;
        phi0 = atan2(dot(n1p, f1.s), dot(n1p, f1.r));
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
            float3 D2 = (length(vn) > 0.5f) ? safeUnit(perpVec(cm, vn)) : safeUnit(D0 + D4);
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

inline float3 evalQuadPos(StructuredBuffer<float4> edgeTables, StructuredBuffer<uint4> cellDefs,
                          StructuredBuffer<float4> cellPackets, uint ci, uint base, float u, float v) {
    if (v <= 1e-6f || u >= 1.0f - 1e-6f || v >= 1.0f - 1e-6f || u <= 1e-6f) {
        uint side = 0u; float sArc = u;
        if (v <= 1e-6f)            { side = 0u; sArc = u; }
        else if (u >= 1.0f - 1e-6f){ side = 1u; sArc = v; }
        else if (v >= 1.0f - 1e-6f){ side = 2u; sArc = 1.0f - u; }
        else                       { side = 3u; sArc = 1.0f - v; }
        return evalEdgeCanonicalArcSrv(edgeTables, cellEdgeSrv(cellDefs, ci, side), sArc);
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
    uint  vid  = task.y;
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
    outVerts[vid] = gv;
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

inline OrgSample evalOrgQuadGpu(StructuredBuffer<float4> cageVerts, StructuredBuffer<float4> cageEdges,
                                StructuredBuffer<uint4> cellDefs, uint ci, float uIn, float vIn) {
    float3 c0[4], c1[4], c2[4], c3[4];
    loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 0u), c0);
    loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 1u), c1);
    loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 2u), c2);
    loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 3u), c3);
    float3 refP = c0[0];
    float3 p00 = float3(0, 0, 0);
    float3 p10 = c0[1] - refP, p20 = c0[2] - refP, p30 = c0[3] - refP;
    float3 p31 = c1[1] - refP, p32 = c1[2] - refP, p33 = c1[3] - refP;
    float3 p23 = c2[1] - refP, p13 = c2[2] - refP, p03 = c2[3] - refP;
    float3 p02 = c3[1] - refP, p01 = c3[2] - refP;
    float3 p11 = p10 + p01 - p00;
    float3 p21 = p20 + p31 - p30;
    float3 p12 = p13 + p02 - p03;
    float3 p22 = p23 + p32 - p33;

    float u = clamp(uIn, 0.0f, 1.0f);
    float v = clamp(vIn, 0.0f, 1.0f);
    float mu = 1.0f - u, mv = 1.0f - v;
    float bu0 = mu * mu * mu, bu1 = 3.0f * mu * mu * u, bu2 = 3.0f * mu * u * u, bu3 = u * u * u;
    float dbu0 = -3.0f * mu * mu, dbu1 = 3.0f * mu * (1.0f - 3.0f * u), dbu2 = 3.0f * u * (2.0f - 3.0f * u), dbu3 = 3.0f * u * u;
    float bv0 = mv * mv * mv, bv1 = 3.0f * mv * mv * v, bv2 = 3.0f * mv * v * v, bv3 = v * v * v;
    float dbv0 = -3.0f * mv * mv, dbv1 = 3.0f * mv * (1.0f - 3.0f * v), dbv2 = 3.0f * v * (2.0f - 3.0f * v), dbv3 = 3.0f * v * v;

    float3 r0 = p00 * bu0 + p10 * bu1 + p20 * bu2 + p30 * bu3;
    float3 r1 = p01 * bu0 + p11 * bu1 + p21 * bu2 + p31 * bu3;
    float3 r2 = p02 * bu0 + p12 * bu1 + p22 * bu2 + p32 * bu3;
    float3 r3 = p03 * bu0 + p13 * bu1 + p23 * bu2 + p33 * bu3;
    float3 pos = refP + r0 * bv0 + r1 * bv1 + r2 * bv2 + r3 * bv3;

    float3 dr0 = p00 * dbu0 + p10 * dbu1 + p20 * dbu2 + p30 * dbu3;
    float3 dr1 = p01 * dbu0 + p11 * dbu1 + p21 * dbu2 + p31 * dbu3;
    float3 dr2 = p02 * dbu0 + p12 * dbu1 + p22 * dbu2 + p32 * dbu3;
    float3 dr3 = p03 * dbu0 + p13 * dbu1 + p23 * dbu2 + p33 * dbu3;
    float3 du = dr0 * bv0 + dr1 * bv1 + dr2 * bv2 + dr3 * bv3;
    float3 dv = r0 * dbv0 + r1 * dbv1 + r2 * dbv2 + r3 * dbv3;
    float3 rawN = cross(du, dv);
    if (dot(rawN, rawN) < 1e-18f) {
        float uc = clamp(u, 1e-3f, 1.0f - 1e-3f), vc = clamp(v, 1e-3f, 1.0f - 1e-3f);
        float mcu = 1.0f - uc, mcv = 1.0f - vc;
        float cbu0 = mcu * mcu * mcu, cbu1 = 3.0f * mcu * mcu * uc, cbu2 = 3.0f * mcu * uc * uc, cbu3 = uc * uc * uc;
        float cdbu0 = -3.0f * mcu * mcu, cdbu1 = 3.0f * mcu * (1.0f - 3.0f * uc), cdbu2 = 3.0f * uc * (2.0f - 3.0f * uc), cdbu3 = 3.0f * uc * uc;
        float cbv0 = mcv * mcv * mcv, cbv1 = 3.0f * mcv * mcv * vc, cbv2 = 3.0f * mcv * vc * vc, cbv3 = vc * vc * vc;
        float cdbv0 = -3.0f * mcv * mcv, cdbv1 = 3.0f * mcv * (1.0f - 3.0f * vc), cdbv2 = 3.0f * vc * (2.0f - 3.0f * vc), cdbv3 = 3.0f * vc * vc;
        float3 cr0 = p00 * cbu0 + p10 * cbu1 + p20 * cbu2 + p30 * cbu3;
        float3 cr1 = p01 * cbu0 + p11 * cbu1 + p21 * cbu2 + p31 * cbu3;
        float3 cr2 = p02 * cbu0 + p12 * cbu1 + p22 * cbu2 + p32 * cbu3;
        float3 cr3 = p03 * cbu0 + p13 * cbu1 + p23 * cbu2 + p33 * cbu3;
        float3 cdr0 = p00 * cdbu0 + p10 * cdbu1 + p20 * cdbu2 + p30 * cdbu3;
        float3 cdr1 = p01 * cdbu0 + p11 * cdbu1 + p21 * cdbu2 + p31 * cdbu3;
        float3 cdr2 = p02 * cdbu0 + p12 * cdbu1 + p22 * cdbu2 + p32 * cdbu3;
        float3 cdr3 = p03 * cdbu0 + p13 * cdbu1 + p23 * cdbu2 + p33 * cdbu3;
        rawN = cross(cdr0 * cbv0 + cdr1 * cbv1 + cdr2 * cbv2 + cdr3 * cbv3,
                     cr0 * cdbv0 + cr1 * cdbv1 + cr2 * cdbv2 + cr3 * cdbv3);
    }
    if (v <= 1e-6f)            pos = evalEdgeCanonicalOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 0u), u);
    else if (u >= 1.0f - 1e-6f) pos = evalEdgeCanonicalOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 1u), v);
    else if (v >= 1.0f - 1e-6f) pos = evalEdgeCanonicalOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 2u), 1.0f - u);
    else if (u <= 1e-6f)       pos = evalEdgeCanonicalOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 3u), 1.0f - v);
    OrgSample res;
    res.pos  = pos;
    res.norm = safeNorm(rawN);
    return res;
}

inline OrgSample evalOrgTriGpu(StructuredBuffer<float4> cageVerts, StructuredBuffer<float4> cageEdges,
                               StructuredBuffer<uint4> cellDefs, uint ci, float w1In, float w2In) {
    float3 c0[4], c1[4], c2[4];
    loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 0u), c0);
    loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 1u), c1);
    loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 2u), c2);
    float3 refP = c0[0];
    float3 b300 = float3(0, 0, 0), b030 = c0[3] - refP, b003 = c2[0] - refP;
    float3 b210 = c0[1] - refP, b120 = c0[2] - refP;
    float3 b021 = c1[1] - refP, b012 = c1[2] - refP;
    float3 b102 = c2[1] - refP, b201 = c2[2] - refP;
    float3 b111 = 0.25f * (b210 + b120 + b021 + b012 + b102 + b201) - (1.0f / 6.0f) * (b300 + b030 + b003);

    float w1 = max(0.0f, w1In), w2 = max(0.0f, w2In), w0 = max(0.0f, 1.0f - w1 - w2);
    float3 pos = refP
        + (w0 * w0 * w0) * b300 + (w1 * w1 * w1) * b030 + (w2 * w2 * w2) * b003
        + 3.0f * (w0 * w0 * w1 * b210 + w0 * w1 * w1 * b120 + w1 * w1 * w2 * b021
                + w1 * w2 * w2 * b012 + w2 * w2 * w0 * b102 + w2 * w0 * w0 * b201)
        + (6.0f * w0 * w1 * w2) * b111;

    float3 dp0 = 3.0f * (w0 * w0 * b300 + 2.0f * w0 * w1 * b210 + w1 * w1 * b120 + 2.0f * w0 * w2 * b201 + w2 * w2 * b102 + 2.0f * w1 * w2 * b111);
    float3 dp1 = 3.0f * (w0 * w0 * b210 + 2.0f * w0 * w1 * b120 + w1 * w1 * b030 + 2.0f * w1 * w2 * b021 + w2 * w2 * b012 + 2.0f * w0 * w2 * b111);
    float3 dp2 = 3.0f * (w0 * w0 * b201 + 2.0f * w0 * w2 * b102 + w2 * w2 * b003 + 2.0f * w1 * w2 * b012 + w1 * w1 * b021 + 2.0f * w0 * w1 * b111);
    float3 rawN = cross(dp1 - dp0, dp2 - dp0);
    if (dot(rawN, rawN) < 1e-18f) rawN = cross(b030 - b300, b003 - b300);
    if (w2 <= 1e-6f)      pos = evalEdgeCanonicalOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 0u), w1 / max(w0 + w1, 1e-12f));
    else if (w0 <= 1e-6f) pos = evalEdgeCanonicalOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 1u), w2 / max(w1 + w2, 1e-12f));
    else if (w1 <= 1e-6f) pos = evalEdgeCanonicalOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, 2u), w0 / max(w2 + w0, 1e-12f));

    OrgSample res;
    res.pos  = pos;
    res.norm = safeNorm(rawN);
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
                                StructuredBuffer<uint4> cellDefs, uint ci, float x, float y) {
    const float VX[5] = {0.0f, 0.951056516f, 0.587785252f, -0.587785252f, -0.951056516f};
    const float VY[5] = {-1.0f, -0.309016994f, 0.809016994f, 0.809016994f, -0.309016994f};
    const float scaleL = 1.051462224f;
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
    float3 refP = float3(0, 0, 0), acc = float3(0, 0, 0);
    float sumW = 0.0f;
    for (uint k = 0u; k < 5u; ++k) {
        uint prev = (k + 4u) % 5u, next = (k + 1u) % 5u;
        uint opp1 = (k + 2u) % 5u, opp2 = (k + 3u) % 5u;
        float w = (d[next] * d[next]) * (d[opp1] * d[opp1]) * (d[opp2] * d[opp2]);
        float s = d[prev] / max(d[prev] + d[next], 1e-12f);
        float t = d[k] / max(d[k] + d[opp2], 1e-12f);
        float3 eCur[4], ePrev[4];
        loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, k), eCur);
        loadCageEdgePtsOrg(cageVerts, cageEdges, cellEdgeSrv(cellDefs, ci, prev), ePrev);
        float3 Pk = eCur[0];
        float3 q = Pk + (bezEval(eCur[0], eCur[1], eCur[2], eCur[3], s) - Pk)
                      + (bezEval(ePrev[0], ePrev[1], ePrev[2], ePrev[3], 1.0f - t) - Pk);
        if (k == 0u) refP = q;
        acc += (q - refP) * w;
        sumW += w;
    }
    return refP + acc / max(sumW, 1e-24f);
}

inline OrgSample evalOrgPentGpu(StructuredBuffer<float4> cageVerts, StructuredBuffer<float4> cageEdges,
                                StructuredBuffer<uint4> cellDefs, uint ci, float x, float y) {
    float3 pos = evalOrgPentPosGpu(cageVerts, cageEdges, cellDefs, ci, x, y);
    float h = 2e-3f;
    float cx = x * 0.996f, cy = y * 0.996f;
    float3 du = evalOrgPentPosGpu(cageVerts, cageEdges, cellDefs, ci, cx + h, cy)
              - evalOrgPentPosGpu(cageVerts, cageEdges, cellDefs, ci, cx - h, cy);
    float3 dv = evalOrgPentPosGpu(cageVerts, cageEdges, cellDefs, ci, cx, cy + h)
              - evalOrgPentPosGpu(cageVerts, cageEdges, cellDefs, ci, cx, cy - h);
    OrgSample res;
    res.pos  = pos;
    res.norm = safeNorm(cross(du, dv));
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
