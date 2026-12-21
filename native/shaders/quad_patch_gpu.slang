#include "common.slang"

// ============================================================================
// Frame GPU Quad-to-SplinePatch Compute Pipeline (SM 6.6 Bindless)
// Bit-identical GPU implementation of quad_spline_patch.cpp Stage 2:
//   Pass 1: csQuadRelax     -> Ping-pong tangential quad relaxation + full-res BVH projection
//   Pass 2: csQuadBezierFit -> 3x7-sample BVH-projected Schneider least-squares cubic Bezier fit
//   Pass 3: csQuadG1Align   -> G1 collinear smooth tangent alignment across opposite soft segments
// ============================================================================

struct GpuBvhNode {
    float3 bmin;
    uint   first;
    float3 bmax;
    uint   count;
};

struct GpuBvhTri {
    float4 aNx; // xyz = a, w = nx
    float4 bNy; // xyz = b, w = ny
    float4 cNz; // xyz = c, w = nz
};

struct GpuQuadVertTopo {
    uint adjStart;
    uint adjCount;
    uint diagStart;
    uint diagCount;
};

struct GpuQuadVertHard {
    uint hardNb0;
    uint hardNb1;
    uint lockType; // 0 = smooth interior, 1 = 1D crease slider, 2 = 0D pinned corner
    uint incStart;
};

struct GpuQuadSeg {
    uint a;
    uint b;
    uint isHard;
    uint pad;
};

struct QuadPatchPush {
    uint bvhNodesSrv;
    uint bvhTrisSrv;
    uint curPosSrv;
    uint curNrmSrv;
    uint origPosSrv;
    uint vertTopoSrv;
    uint vertHardSrv;
    uint aux0Srv;      // Relax: adjDataSrv  | G1: vertIncCountSrv
    uint aux1Srv;      // Relax: diagDataSrv | G1: incSegDataSrv
    uint segsSrv;      // BezierFit & G1: segsSrv
    uint inHandlesSrv; // G1: inHandlesSrv
    uint out0Uav;      // Relax: nxtPosUav | BezierFit & G1: outHandlesUav
    uint out1Uav;      // Relax: nxtNrmUav
    uint count;        // Relax & G1: QV | BezierFit: numSegs
    uint bvhNodeCount;
    uint flags;        // bit 0 = ultraCoarseSmooth
};
ConstantBuffer<QuadPatchPush> gQpPush : register(b0);

static const uint kInvalidU32 = 0xFFFFFFFFu;

inline float3 qpSafeNorm(float3 v, float3 fallback) {
    float l = length(v);
    return (l > 1e-12f && isfinite(l)) ? (v / l) : fallback;
}

inline float3 qpClosestPointOnTri(float3 p, float3 a, float3 b, float3 c) {
    float3 ab = b - a;
    float3 ac = c - a;
    float3 ap = p - a;
    float d1 = dot(ab, ap);
    float d2 = dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) return a;

    float3 bp = p - b;
    float d3 = dot(ab, bp);
    float d4 = dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return b;

    float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        float v = d1 / max(d1 - d3, 1e-20f);
        return a + ab * v;
    }

    float3 cp = p - c;
    float d5 = dot(ab, cp);
    float d6 = dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return c;

    float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
        float w = d2 / max(d2 - d6, 1e-20f);
        return a + ac * w;
    }

    float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        float denom = (d4 - d3) + (d5 - d6);
        float w = (d4 - d3) / max(denom, 1e-20f);
        return b + (c - b) * w;
    }

    float denom = 1.0f / max(va + vb + vc, 1e-20f);
    float v = vb * denom;
    float w = vc * denom;
    return a + ab * v + ac * w;
}

inline float qpPointAabbDistSq(float3 p, float3 bmin, float3 bmax) {
    float3 q = max(max(bmin - p, float3(0.0f, 0.0f, 0.0f)), p - bmax);
    return dot(q, q);
}

struct QpBvhHit {
    float3 pos;
    float3 nrm;
    float  distSq;
    uint   triIdx;
};

inline QpBvhHit qpQueryBvh(StructuredBuffer<GpuBvhNode> nodes,
                           StructuredBuffer<GpuBvhTri>  tris,
                           uint nodeCount,
                           float3 query) {
    QpBvhHit best;
    best.pos    = float3(0.0f, 0.0f, 0.0f);
    best.nrm    = float3(0.0f, 1.0f, 0.0f);
    best.distSq = 3.402823466e+38f;
    best.triIdx = kInvalidU32;
    if (nodeCount == 0u) return best;

    uint stack[64];
    uint sp = 0u;
    stack[sp++] = 0u;

    while (sp > 0u) {
        uint ni = stack[--sp];
        GpuBvhNode nd = nodes[ni];
        if (qpPointAabbDistSq(query, nd.bmin, nd.bmax) >= best.distSq) {
            continue;
        }
        if (nd.count > 0u) {
            for (uint i = 0u; i < nd.count; ++i) {
                uint t = nd.first + i;
                GpuBvhTri tr = tris[t];
                float3 q = qpClosestPointOnTri(query, tr.aNx.xyz, tr.bNy.xyz, tr.cNz.xyz);
                float3 d = q - query;
                float d2 = dot(d, d);
                if (d2 < best.distSq) {
                    best.distSq = d2;
                    best.pos    = q;
                    best.nrm    = float3(tr.aNx.w, tr.bNy.w, tr.cNz.w);
                    best.triIdx = t;
                }
            }
        } else {
            uint c0 = nd.first;
            uint c1 = nd.first + 1u;
            GpuBvhNode n0 = nodes[c0];
            GpuBvhNode n1 = nodes[c1];
            float d0 = qpPointAabbDistSq(query, n0.bmin, n0.bmax);
            float d1 = qpPointAabbDistSq(query, n1.bmin, n1.bmax);
            if (d0 < d1) {
                if (d1 < best.distSq && sp < 64u) stack[sp++] = c1;
                if (d0 < best.distSq && sp < 64u) stack[sp++] = c0;
            } else {
                if (d0 < best.distSq && sp < 64u) stack[sp++] = c0;
                if (d1 < best.distSq && sp < 64u) stack[sp++] = c1;
            }
        }
    }
    return best;
}

// ============================================================================
// Pass 1: Tangential Quad Relaxation + Full-Res BVH Projection
// ============================================================================
[shader("compute")]
[numthreads(64, 1, 1)]
void csQuadRelax(uint3 dtid : SV_DispatchThreadID) {
    uint q = dtid.x + dtid.y * (65535u * 64u);
    uint QV = gQpPush.count;
    if (q >= QV) return;

    StructuredBuffer<GpuBvhNode>      bvhNodes = ResourceDescriptorHeap[gQpPush.bvhNodesSrv];
    StructuredBuffer<GpuBvhTri>       bvhTris  = ResourceDescriptorHeap[gQpPush.bvhTrisSrv];
    StructuredBuffer<float4>          curPos   = ResourceDescriptorHeap[gQpPush.curPosSrv];
    StructuredBuffer<float4>          curNrm   = ResourceDescriptorHeap[gQpPush.curNrmSrv];
    StructuredBuffer<float4>          origPos  = ResourceDescriptorHeap[gQpPush.origPosSrv];
    StructuredBuffer<GpuQuadVertTopo> vertTopo = ResourceDescriptorHeap[gQpPush.vertTopoSrv];
    StructuredBuffer<GpuQuadVertHard> vertHard = ResourceDescriptorHeap[gQpPush.vertHardSrv];
    StructuredBuffer<uint>            adjData  = ResourceDescriptorHeap[gQpPush.aux0Srv];
    StructuredBuffer<uint>            diagData = ResourceDescriptorHeap[gQpPush.aux1Srv];
    RWStructuredBuffer<float4>        nxtPos   = ResourceDescriptorHeap[gQpPush.out0Uav];
    RWStructuredBuffer<float4>        nxtNrm   = ResourceDescriptorHeap[gQpPush.out1Uav];

    float4 cp4 = curPos[q];
    float4 cn4 = curNrm[q];
    float3 pq = cp4.xyz;
    float edgeScale = cp4.w;
    float3 nq = cn4.xyz;
    GpuQuadVertTopo vt = vertTopo[q];
    GpuQuadVertHard vh = vertHard[q];

    if (vh.lockType == 2u || vt.adjCount == 0u) {
        nxtPos[q] = cp4;
        nxtNrm[q] = cn4;
        return;
    }

    bool ultraCoarseSmooth = (gQpPush.flags & 1u) != 0u;
    float3 target = pq;

    if (vh.lockType == 1u && vh.hardNb0 < QV && vh.hardNb1 < QV) {
        float3 pA = curPos[vh.hardNb0].xyz;
        float3 pB = curPos[vh.hardNb1].xyz;
        float3 tDir = qpSafeNorm(pB - pA, float3(1.0f, 0.0f, 0.0f));
        float3 mid  = (pA + pB) * 0.5f;
        target = pq + tDir * (dot(mid - pq, tDir) * 0.30f);
    } else if (ultraCoarseSmooth) {
        float3 rep = float3(0.0f, 0.0f, 0.0f);
        for (uint j = 0u; j < QV; ++j) {
            if (j == q) continue;
            float3 d = pq - curPos[j].xyz;
            float d2 = max(dot(d, d), 1e-4f);
            rep += d / (d2 * sqrt(d2));
        }
        float3 avgEdge = float3(0.0f, 0.0f, 0.0f);
        for (uint k = 0u; k < vt.adjCount; ++k) {
            avgEdge += curPos[adjData[vt.adjStart + k]].xyz;
        }
        avgEdge /= float(vt.adjCount);
        float3 pull = avgEdge - pq;
        rep  -= nq * dot(rep, nq);
        pull -= nq * dot(pull, nq);
        float repLen = length(rep);
        if (repLen > 1e-6f) rep *= min(repLen * 0.04f, 0.06f) / repLen;
        float pullLen = length(pull);
        if (pullLen > 1e-6f) pull *= min(pullLen * 0.15f, 0.04f) / pullLen;
        target = pq + rep + pull;
    } else {
        float3 avgEdge = float3(0.0f, 0.0f, 0.0f);
        for (uint k = 0u; k < vt.adjCount; ++k) {
            avgEdge += curPos[adjData[vt.adjStart + k]].xyz;
        }
        avgEdge /= float(vt.adjCount);
        float3 desired = avgEdge;
        if (vt.diagCount > 0u) {
            float3 avgDiag = float3(0.0f, 0.0f, 0.0f);
            for (uint k = 0u; k < vt.diagCount; ++k) {
                avgDiag += curPos[diagData[vt.diagStart + k]].xyz;
            }
            avgDiag /= float(vt.diagCount);
            desired = avgEdge * 0.80f + avgDiag * 0.20f;
        }
        float3 delta = desired - pq;
        delta -= nq * dot(delta, nq);
        target = pq + delta * 0.40f;
    }

    QpBvhHit h = qpQueryBvh(bvhNodes, bvhTris, gQpPush.bvhNodeCount, target);
    if (h.triIdx != kInvalidU32) {
        float stepLimit = ultraCoarseSmooth ? 0.25f : max(length(target - pq) * 2.2f, 0.002f);
        float3 origP = origPos[q].xyz;
        bool withinDrift = ultraCoarseSmooth || (QV <= 64u) || (length(h.pos - origP) <= edgeScale * 0.45f);
        if (withinDrift && dot(h.nrm, nq) > 0.05f && length(h.pos - target) <= stepLimit) {
            float3 nn = qpSafeNorm(nq * 0.40f + h.nrm * 0.60f, nq);
            nxtPos[q] = float4(h.pos, edgeScale);
            nxtNrm[q] = float4(nn, cn4.w);
            return;
        }
    }
    nxtPos[q] = cp4;
    nxtNrm[q] = cn4;
}

// ============================================================================
// Pass 2: BVH-Projected Schneider Closed-Form Cubic Bezier Handle Fit
// ============================================================================
[shader("compute")]
[numthreads(64, 1, 1)]
void csQuadBezierFit(uint3 dtid : SV_DispatchThreadID) {
    uint si = dtid.x + dtid.y * (65535u * 64u);
    if (si >= gQpPush.count) return;

    StructuredBuffer<GpuBvhNode> bvhNodes   = ResourceDescriptorHeap[gQpPush.bvhNodesSrv];
    StructuredBuffer<GpuBvhTri>  bvhTris    = ResourceDescriptorHeap[gQpPush.bvhTrisSrv];
    StructuredBuffer<float4>     curPos     = ResourceDescriptorHeap[gQpPush.curPosSrv];
    StructuredBuffer<float4>     curNrm     = ResourceDescriptorHeap[gQpPush.curNrmSrv];
    StructuredBuffer<GpuQuadSeg> segs       = ResourceDescriptorHeap[gQpPush.segsSrv];
    RWStructuredBuffer<float4>   outHandles = ResourceDescriptorHeap[gQpPush.out0Uav];

    GpuQuadSeg sg = segs[si];
    float3 P0 = curPos[sg.a].xyz;
    float3 P3 = curPos[sg.b].xyz;
    float3 nA = curNrm[sg.a].xyz;
    float3 nB = curNrm[sg.b].xyz;
    float3 chord = P3 - P0;
    float clen = length(chord);
    bool isHard = (sg.isHard != 0u);

    float3 ha = chord * (1.0f / 3.0f);
    float3 hb = chord * (-1.0f / 3.0f);
    float3 edgeAvgNrm = qpSafeNorm(nA + nB, nA);

    if (!isHard && clen > 1e-7f) {
        float3 tA = chord - nA * dot(chord, nA);
        float3 tB = (P0 - P3) - nB * dot(P0 - P3, nB);
        if (length(tA) > clen * 0.25f) ha = qpSafeNorm(tA, chord) * (clen / 3.0f);
        if (length(tB) > clen * 0.25f) hb = qpSafeNorm(tB, -chord) * (clen / 3.0f);
    }

    if (clen >= 1e-7f) {
        float3 pts[9];
        float  tArr[9];
        pts[0] = P0;
        pts[8] = P3;
        tArr[0] = 0.0f;

        for (int iter = 0; iter < 3; ++iter) {
            float3 P1i = P0 + ha;
            float3 P2i = P3 + hb;
            for (uint k = 1u; k <= 7u; ++k) {
                float t = float(k) * 0.125f;
                float u = 1.0f - t;
                float3 q = P0 * (u * u * u) + P1i * (3.0f * u * u * t) + P2i * (3.0f * u * t * t) + P3 * (t * t * t);
                QpBvhHit h = qpQueryBvh(bvhNodes, bvhTris, gQpPush.bvhNodeCount, q);
                if (h.triIdx != kInvalidU32 && (isHard || dot(h.nrm, edgeAvgNrm) > -0.25f)) {
                    pts[k] = h.pos;
                } else {
                    pts[k] = q;
                }
            }

            float totalLen = 0.0f;
            for (uint i = 1u; i < 9u; ++i) {
                totalLen += length(pts[i] - pts[i - 1u]);
                tArr[i] = totalLen;
            }
            if (totalLen >= 1e-7f) {
                float invTot = 1.0f / totalLen;
                for (uint i = 1u; i < 9u; ++i) tArr[i] *= invTot;

                float a00 = 0.0f, a01 = 0.0f, a11 = 0.0f;
                float3 x0 = float3(0.0f, 0.0f, 0.0f);
                float3 x1 = float3(0.0f, 0.0f, 0.0f);
                for (uint i = 1u; i < 8u; ++i) {
                    float ti = tArr[i];
                    float u  = 1.0f - ti;
                    float b0 = u * u * u;
                    float b1 = 3.0f * u * u * ti;
                    float b2 = 3.0f * u * ti * ti;
                    float b3 = ti * ti * ti;
                    float3 rhs = pts[i] - P0 * b0 - P3 * b3;
                    a00 += b1 * b1;
                    a01 += b1 * b2;
                    a11 += b2 * b2;
                    x0  += rhs * b1;
                    x1  += rhs * b2;
                }

                float reg = 0.006f;
                a00 += reg;
                a11 += reg;
                x0  += (P0 + ha) * reg;
                x1  += (P3 + hb) * reg;

                float det = a00 * a11 - a01 * a01;
                if (abs(det) >= 1e-10f) {
                    float invDet = 1.0f / det;
                    float3 P1 = (x0 * a11 - x1 * a01) * invDet;
                    float3 P2 = (x1 * a00 - x0 * a01) * invDet;
                    float3 nha = P1 - P0;
                    float3 nhb = P2 - P3;
                    float maxH = clen * 0.46f;
                    float la = length(nha);
                    float lb = length(nhb);
                    if (la > maxH) nha *= maxH / la;
                    if (lb > maxH) nhb *= maxH / lb;
                    ha = nha;
                    hb = nhb;
                }
            }
        }
    }

    outHandles[si * 2u + 0u] = float4(ha, 0.0f);
    outHandles[si * 2u + 1u] = float4(hb, 0.0f);
}

// ============================================================================
// Pass 3: G1 Collinear Smooth Tangent Alignment Across Opposite Soft Segments
// ============================================================================
[shader("compute")]
[numthreads(64, 1, 1)]
void csQuadG1Align(uint3 dtid : SV_DispatchThreadID) {
    uint vi = dtid.x + dtid.y * (65535u * 64u);
    if (vi >= gQpPush.count) return;

    StructuredBuffer<GpuQuadVertHard> vertHard     = ResourceDescriptorHeap[gQpPush.vertHardSrv];
    StructuredBuffer<uint>            vertIncCount = ResourceDescriptorHeap[gQpPush.aux0Srv];
    StructuredBuffer<uint>            incSegData   = ResourceDescriptorHeap[gQpPush.aux1Srv];
    StructuredBuffer<GpuQuadSeg>      segs         = ResourceDescriptorHeap[gQpPush.segsSrv];
    StructuredBuffer<float4>          inHandles    = ResourceDescriptorHeap[gQpPush.inHandlesSrv];
    RWStructuredBuffer<float4>        outHandles   = ResourceDescriptorHeap[gQpPush.out0Uav];

    uint cnt   = vertIncCount[vi];
    uint start = vertHard[vi].incStart;

    for (uint i = 0u; i < cnt; ++i) {
        uint packedA  = incSegData[start + i];
        uint sA       = packedA >> 1u;
        uint atStartA = packedA & 1u;
        uint slotA    = sA * 2u + (atStartA != 0u ? 0u : 1u);
        float4 hA4    = inHandles[slotA];

        if (cnt < 2u || segs[sA].isHard != 0u) {
            outHandles[slotA] = hA4;
            continue;
        }

        float3 hA = hA4.xyz;
        float lA  = length(hA);
        if (lA < 1e-7f) {
            outHandles[slotA] = hA4;
            continue;
        }
        float3 dA = hA / lA;

        int bestJ = -1;
        float bestDot = -0.55f;
        for (uint j = 0u; j < cnt; ++j) {
            if (j == i) continue;
            uint packedB  = incSegData[start + j];
            uint sB       = packedB >> 1u;
            uint atStartB = packedB & 1u;
            if (segs[sB].isHard != 0u) continue;
            float3 hB = inHandles[sB * 2u + (atStartB != 0u ? 0u : 1u)].xyz;
            float lB  = length(hB);
            if (lB < 1e-7f) continue;
            float dp = dot(dA, hB) / lB;
            if (dp < bestDot) {
                bestDot = dp;
                bestJ = int(j);
            }
        }

        if (bestJ >= 0) {
            uint packedB  = incSegData[start + uint(bestJ)];
            uint sB       = packedB >> 1u;
            uint atStartB = packedB & 1u;
            float3 hB     = inHandles[sB * 2u + (atStartB != 0u ? 0u : 1u)].xyz;
            float lB      = length(hB);
            float3 avg    = dA - hB / lB;
            float al      = length(avg);
            if (al > 1e-7f) {
                outHandles[slotA] = float4(avg * (lA / al), 0.0f);
                continue;
            }
        }
        outHandles[slotA] = hA4;
    }
}
