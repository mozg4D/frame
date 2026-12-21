// Single-source Unite Jacobi/Newton SDF surface relaxation & validation shaders.
// Compiled to DXIL (cs_6_6) via native/CMakeLists.txt and synced to #frame-unite-relax-wgsl via tools/sync-slang-wgsl.mjs.

struct UniteRelaxParams {
    uint4  counts;    // x: vertexCount, y: triangleCount, z: fieldMode, w: curveMode
    uint4  dims;      // x: nx, y: ny, z: nz, w: validateCurveBypass
    float4 origin;    // xyz: grid origin, w: invPitch
    float4 fieldInfo; // x: pitch, y: arg0, z: arg1, w: arg2
    float4 relaxA;    // x: damping, y: normalAgreement, z: curvatureWeight, w: epsilonMm
    float4 relaxB;    // x: projectionTolMm, y: minAreaRatio, z: maxStepMm, w: scale
    uint4  relaxC;    // x: projIters, y: retainFailed, z: iteration, w: attempt
};

[[vk::binding(0, 0)]]  RWStructuredBuffer<float>         gPosA        : register(u0);
[[vk::binding(1, 0)]]  RWStructuredBuffer<float>         gPosB        : register(u1);
[[vk::binding(2, 0)]]  RWStructuredBuffer<float>         gProposal    : register(u2);
[[vk::binding(3, 0)]]  RWStructuredBuffer<float4>        gRefNormals  : register(u3);
[[vk::binding(4, 0)]]  RWStructuredBuffer<float4>        gNormals     : register(u4);
[[vk::binding(5, 0)]]  RWStructuredBuffer<Atomic<uint>>  gVertexState : register(u5);
[[vk::binding(6, 0)]]  StructuredBuffer<uint>            gAdjBuf      : register(t0);
[[vk::binding(7, 0)]]  StructuredBuffer<uint>            gIndices     : register(t1);
[[vk::binding(8, 0)]]  StructuredBuffer<int>             gFieldBuf    : register(t2);
[[vk::binding(9, 0)]]  RWStructuredBuffer<Atomic<uint>>  gStatusBuf   : register(u6);
[[vk::binding(10, 0)]] ConstantBuffer<UniteRelaxParams>  gP           : register(b0);

bool relaxIsFiniteF(float x) {
    return (asuint(x) & 0x7f800000u) != 0x7f800000u;
}

bool relaxIsFinite3(float3 v) {
    return relaxIsFiniteF(v.x) && relaxIsFiniteF(v.y) && relaxIsFiniteF(v.z);
}

float3 relaxLoadPosA(uint v) {
    uint k = 3u * v;
    return float3(gPosA[k], gPosA[k + 1u], gPosA[k + 2u]);
}

float3 relaxLoadPosB(uint v) {
    uint k = 3u * v;
    return float3(gPosB[k], gPosB[k + 1u], gPosB[k + 2u]);
}

void relaxStorePosB(uint v, float3 q) {
    uint k = 3u * v;
    gPosB[k] = q.x;
    gPosB[k + 1u] = q.y;
    gPosB[k + 2u] = q.z;
}

uint relaxLinear(uint3 g) {
    return g.x + g.y * 4194240u;
}

float relaxReadGridSample(uint x, uint y, uint z) {
    uint bx = x >> 3u;
    uint by = y >> 3u;
    uint bz = z >> 3u;
    uint tx = uint(gFieldBuf[0]);
    uint ty = uint(gFieldBuf[1]);
    int m = gFieldBuf[4u + bx + tx * (by + ty * bz)];
    if (m < 0) return (m == -2) ? 4095.0f : -4095.0f;
    uint lx = x & 7u;
    uint ly = y & 7u;
    uint lz = z & 7u;
    uint lid = lx + ((ly + (lz << 3u)) << 3u);
    uint word = asuint(gFieldBuf[4u + uint(gFieldBuf[3]) + (uint(m) << 8u) + (lid >> 1u)]) >> ((lid & 1u) * 16u);
    return float(asint(word << 16u) >> 16);
}

float4 relaxSampleField(float3 pos) {
    if (!relaxIsFinite3(pos)) return float4(0.0f, 0.0f, 0.0f, 1e38f);
    float3 g = (pos - gP.origin.xyz) * gP.origin.w;
    float3 maxG = float3(gP.dims.xyz - uint3(1u, 1u, 1u));
    if (g.x < 0.0f || g.y < 0.0f || g.z < 0.0f || g.x > maxG.x || g.y > maxG.y || g.z > maxG.z) {
        return float4(0.0f, 0.0f, 0.0f, 1e38f);
    }
    uint ix = min(uint(floor(g.x)), gP.dims.x - 2u);
    uint iy = min(uint(floor(g.y)), gP.dims.y - 2u);
    uint iz = min(uint(floor(g.z)), gP.dims.z - 2u);
    float tx = g.x - float(ix);
    float ty = g.y - float(iy);
    float tz = g.z - float(iz);
    float c000 = relaxReadGridSample(ix, iy, iz);
    float c100 = relaxReadGridSample(ix + 1u, iy, iz);
    float c010 = relaxReadGridSample(ix, iy + 1u, iz);
    float c110 = relaxReadGridSample(ix + 1u, iy + 1u, iz);
    float c001 = relaxReadGridSample(ix, iy, iz + 1u);
    float c101 = relaxReadGridSample(ix + 1u, iy, iz + 1u);
    float c011 = relaxReadGridSample(ix, iy + 1u, iz + 1u);
    float c111 = relaxReadGridSample(ix + 1u, iy + 1u, iz + 1u);
    float fx0 = 1.0f - tx;
    float fy0 = 1.0f - ty;
    float fz0 = 1.0f - tz;
    float c00 = lerp(c000, c100, tx);
    float c01 = lerp(c001, c101, tx);
    float c10 = lerp(c010, c110, tx);
    float c11 = lerp(c011, c111, tx);
    float c0 = lerp(c00, c10, ty);
    float c1 = lerp(c01, c11, ty);
    float phi = lerp(c0, c1, tz) * (-gP.fieldInfo.x / 4095.0f);
    float inv = -1.0f / 4095.0f;
    float gx = ((c100 - c000) * fy0 * fz0 + (c110 - c010) * ty * fz0 + (c101 - c001) * fy0 * tz + (c111 - c011) * ty * tz) * inv;
    float gy = ((c010 - c000) * fx0 * fz0 + (c110 - c100) * tx * fz0 + (c011 - c001) * fx0 * tz + (c111 - c101) * tx * tz) * inv;
    float gz = ((c001 - c000) * fx0 * fy0 + (c101 - c100) * tx * fy0 + (c011 - c010) * fx0 * ty + (c111 - c110) * tx * ty) * inv;
    return float4(gx, gy, gz, phi);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void relaxInit(uint3 g : SV_DispatchThreadID) {
    uint v = relaxLinear(g);
    if (v >= gP.counts.x) return;
    float4 fg = relaxSampleField(relaxLoadPosA(v));
    float m = length(fg.xyz);
    float3 n = (m > 0.0f && relaxIsFiniteF(m)) ? (fg.xyz / m) : float3(0.0f, 0.0f, 0.0f);
    float cap = gRefNormals[v].w;
    gRefNormals[v] = float4(n, cap);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void relaxPrepare(uint3 g : SV_DispatchThreadID) {
    uint v = relaxLinear(g);
    if (v >= gP.counts.x) return;
    float3 pos = relaxLoadPosA(v);
    float4 fg = relaxSampleField(pos);
    float mag = length(fg.xyz);
    float3 curN = (mag > 0.0f && relaxIsFiniteF(mag)) ? (fg.xyz / mag) : float3(0.0f, 0.0f, 0.0f);
    uint beg = gAdjBuf[v];
    uint end = gAdjBuf[v + 1u];
    float minEdge = 1e38f;
    for (uint e = beg; e < end; e += 1u) {
        float3 q = relaxLoadPosA(gAdjBuf[e]);
        minEdge = min(minEdge, length(q - pos));
    }
    float limit = 0.35f * minEdge;
    limit = min(limit, gP.relaxB.z);
    limit = min(limit, gRefNormals[v].w);
    if (!(limit > 0.0f) || !relaxIsFiniteF(limit)) limit = 0.0f;
    gNormals[v] = float4(curN, limit);
    uint st = gVertexState[v].load();
    uint cls = st & 3u;
    bool frozen = false;
    if (cls == 0u) {
        frozen = true;
        gStatusBuf[2].add(1u);
    } else if (cls == 1u) {
        frozen = true;
        gStatusBuf[3].add(1u);
    } else if (!(limit > 0.0f) || !(mag > 0.0f) || !relaxIsFiniteF(mag) || dot(gRefNormals[v].xyz, curN) <= gP.relaxA.y) {
        frozen = true;
        gStatusBuf[4].add(1u);
    }
    gVertexState[v].store((st & 0xffu) | ((frozen ? 1u : 0u) << 8u));
}

[shader("compute")]
[numthreads(64, 1, 1)]
void relaxPropose(uint3 g : SV_DispatchThreadID) {
    uint v = relaxLinear(g);
    if (v >= gP.counts.x) return;
    float3 pos = relaxLoadPosA(v);
    uint p3 = 3u * v;
    gProposal[p3] = pos.x;
    gProposal[p3 + 1u] = pos.y;
    gProposal[p3 + 2u] = pos.z;
    uint st = gVertexState[v].load();
    if (((st >> 8u) & 1u) != 0u) return;
    uint cls = st & 3u;
    uint deg = (st >> 4u) & 15u;
    float4 nw = gNormals[v];
    float3 n = nw.xyz;
    float limit = nw.w;
    float3 d = float3(0.0f, 0.0f, 0.0f);
    float totalW = 0.0f;
    if (cls == 1u && deg == 2u) {
        uint cb = gP.counts.x + 1u + 2u * v;
        for (uint e = 0u; e < 2u; e += 1u) {
            uint q = gAdjBuf[cb + e];
            if (q < gP.counts.x) d += relaxLoadPosA(q) - pos;
        }
        totalW = 2.0f;
    } else {
        uint beg = gAdjBuf[v];
        uint end = gAdjBuf[v + 1u];
        for (uint e = beg; e < end; e += 1u) {
            uint q = gAdjBuf[e];
            float cosVal = clamp(dot(n, gNormals[q].xyz), -1.0f, 1.0f);
            float w = 1.0f + gP.relaxA.z * (1.0f - cosVal);
            d += (relaxLoadPosA(q) - pos) * w;
            totalW += w;
        }
    }
    if (!(totalW > 0.0f)) return;
    d /= totalW;
    if (cls == 2u) d -= dot(d, n) * n;
    d *= gP.relaxA.x;
    float step = length(d);
    if (step > limit) d *= limit / step;
    float3 outP = pos + d;
    gProposal[p3] = outP.x;
    gProposal[p3 + 1u] = outP.y;
    gProposal[p3 + 2u] = outP.z;
}

bool relaxWithinDistTol(float3 pos) {
    float4 fg = relaxSampleField(pos);
    if (!relaxIsFiniteF(fg.w) || abs(fg.w) >= 1e37f) return false;
    float mag = length(fg.xyz);
    if (!(mag > 0.0f) || !relaxIsFiniteF(mag)) return false;
    float dist = abs(fg.w) / mag;
    return relaxIsFiniteF(dist) && dist <= gP.relaxA.w;
}

float relaxSampleDistEst(float3 pos) {
    float4 fg = relaxSampleField(pos);
    if (!relaxIsFiniteF(fg.w) || abs(fg.w) >= 1e37f) return 1e38f;
    float mag = length(fg.xyz);
    if (!(mag > 0.0f) || !relaxIsFiniteF(mag)) return 1e38f;
    return abs(fg.w) / mag;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void relaxProject(uint3 g : SV_DispatchThreadID) {
    uint v = relaxLinear(g);
    if (v >= gP.counts.x) return;
    float3 oldPos = relaxLoadPosA(v);
    uint st = gVertexState[v].load();
    if (((st >> 8u) & 1u) != 0u) {
        relaxStorePosB(v, oldPos);
        return;
    }
    uint p3 = 3u * v;
    float3 prop = float3(gProposal[p3], gProposal[p3 + 1u], gProposal[p3 + 2u]);
    float3 cand = oldPos + gP.relaxB.w * (prop - oldPos);
    float maxTravel = gNormals[v].w;
    bool ok = false;
    {
        float3 refN = gRefNormals[v].xyz;
        uint maxIters = gP.relaxC.x;
        for (uint it = 0u; it <= maxIters; it += 1u) {
            float4 fg = relaxSampleField(cand);
            float mag2 = dot(fg.xyz, fg.xyz);
            if (!relaxIsFiniteF(fg.w) || abs(fg.w) >= 1e37f || !relaxIsFiniteF(mag2) || mag2 <= 1e-20f) {
                ok = false;
                break;
            }
            float mag = sqrt(mag2);
            if (dot(refN, fg.xyz) / mag <= gP.relaxA.y) {
                ok = false;
                break;
            }
            if (abs(fg.w) / mag <= gP.relaxB.x) {
                ok = true;
                break;
            }
            if (it == maxIters) {
                ok = (gP.relaxC.y != 0u) && (abs(fg.w) / mag <= gP.relaxA.w);
                break;
            }
            cand -= (fg.w / mag2) * fg.xyz;
            if (length(cand - oldPos) > maxTravel) {
                ok = false;
                break;
            }
        }
        if (ok && gP.relaxC.y != 0u && !(length(cand - oldPos) <= maxTravel && relaxWithinDistTol(cand))) {
            ok = false;
        }
    }
    if (ok) {
        relaxStorePosB(v, cand);
    } else if (gP.relaxC.y != 0u) {
        relaxStorePosB(v, oldPos);
        gStatusBuf[1].add(1u);
    } else {
        relaxStorePosB(v, oldPos);
        gStatusBuf[0].or(1u);
    }
}

void relaxRecordMetric(uint slot, float val) {
    uint bits = (relaxIsFiniteF(val) && val >= 0.0f) ? asuint(max(val, 0.0f)) : 0x7f800000u;
    gStatusBuf[slot].max(bits);
}

bool relaxCheckDistSample(float3 pos) {
    float4 fg = relaxSampleField(pos);
    if (!relaxIsFiniteF(fg.w) || abs(fg.w) >= 1e37f) {
        gStatusBuf[5].max(0x7f800000u);
        gStatusBuf[6].max(0x7f800000u);
        return false;
    }
    relaxRecordMetric(5u, abs(fg.w));
    float mag = length(fg.xyz);
    if (!(mag > 0.0f) || !relaxIsFiniteF(mag)) {
        gStatusBuf[6].max(0x7f800000u);
        return false;
    }
    float dist = abs(fg.w) / mag;
    if (!(dist >= 0.0f) || !relaxIsFiniteF(dist)) {
        gStatusBuf[6].max(0x7f800000u);
        return false;
    }
    relaxRecordMetric(6u, dist);
    return dist <= gP.relaxA.w;
}

bool relaxCheckTriSample(float3 oldPos, float3 newPos) {
    if (gP.relaxC.y == 0u) return relaxCheckDistSample(newPos);
    float dist = relaxSampleDistEst(newPos);
    if (!(dist >= 0.0f) || !relaxIsFiniteF(dist) || dist >= 1e37f) {
        relaxRecordMetric(6u, dist);
        return false;
    }
    if (dist <= gP.relaxA.w) {
        relaxRecordMetric(6u, dist);
        return true;
    }
    float oldDist = relaxSampleDistEst(oldPos);
    if (relaxIsFiniteF(oldDist) && oldDist < 1e37f && dist <= max(gP.relaxA.w, oldDist * 1.02f + 0.01f * gP.fieldInfo.x)) {
        relaxRecordMetric(6u, dist);
        return true;
    }
    relaxRecordMetric(6u, dist);
    return false;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void relaxValidateVerts(uint3 g : SV_DispatchThreadID) {
    uint v = relaxLinear(g);
    if (v >= gP.counts.x) return;
    float3 cand = relaxLoadPosB(v);
    float3 inp = relaxLoadPosA(v);
    if (!relaxIsFinite3(cand)) {
        gStatusBuf[0].or(1u);
        return;
    }
    float disp = length(cand - inp);
    relaxRecordMetric(7u, disp);
    uint st = gVertexState[v].load();
    uint frozen = (st >> 8u) & 1u;
    if (!relaxIsFiniteF(disp) || disp > gNormals[v].w || (frozen != 0u && disp != 0.0f)) {
        gStatusBuf[0].or(2u);
    }
    bool badV = false;
    if (disp > 0.0f) {
        float4 fg = relaxSampleField(cand);
        float mag = length(fg.xyz);
        float agree = (mag > 0.0f && relaxIsFiniteF(mag)) ? (dot(gRefNormals[v].xyz, fg.xyz) / mag) : -1.0f;
        if (!(agree > gP.relaxA.y)) {
            gStatusBuf[0].or(4u);
            badV = true;
        }
    }
    if (disp > 0.0f || gP.relaxC.y == 0u) {
        if (!relaxCheckDistSample(cand)) {
            gStatusBuf[0].or(16u);
            badV = true;
        }
    }
    if (badV && gP.relaxC.y != 0u && gP.relaxB.w <= 0.25f) {
        gVertexState[v].or(256u);
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void relaxValidateTris(uint3 g : SV_DispatchThreadID) {
    uint t = relaxLinear(g);
    if (t >= gP.counts.y) return;
    uint ia = gIndices[3u * t];
    uint ib = gIndices[3u * t + 1u];
    uint ic = gIndices[3u * t + 2u];
    float3 oa = relaxLoadPosA(ia);
    float3 ob = relaxLoadPosA(ib);
    float3 oc = relaxLoadPosA(ic);
    float3 ca = relaxLoadPosB(ia);
    float3 cb = relaxLoadPosB(ib);
    float3 cc = relaxLoadPosB(ic);
    if (gP.relaxC.y != 0u &&
        ca.x == oa.x && ca.y == oa.y && ca.z == oa.z &&
        cb.x == ob.x && cb.y == ob.y && cb.z == ob.z &&
        cc.x == oc.x && cc.y == oc.y && cc.z == oc.z) {
        return;
    }
    float3 n = cross(ob - oa, oc - oa);
    float3 m = cross(cb - ca, cc - ca);
    float oldA2 = dot(n, n);
    float newA2 = dot(m, m);
    float minA2 = oldA2 * gP.relaxB.y * gP.relaxB.y;
    bool badTri = false;
    if (!(oldA2 > 0.0f) || !(newA2 > minA2) || !(dot(n, m) > 0.0f)) {
        gStatusBuf[0].or(8u);
        if (gP.relaxC.y != 0u && gP.relaxB.w <= 0.25f) badTri = true;
    }
    bool badDist = false;
    if (!relaxCheckTriSample((oa + ob) * 0.5f, (ca + cb) * 0.5f)) badDist = true;
    if (!relaxCheckTriSample((ob + oc) * 0.5f, (cb + cc) * 0.5f)) badDist = true;
    if (!relaxCheckTriSample((oc + oa) * 0.5f, (cc + ca) * 0.5f)) badDist = true;
    if (!relaxCheckTriSample((oa + ob + oc) / 3.0f, (ca + cb + cc) / 3.0f)) badDist = true;
    if (badDist) {
        gStatusBuf[0].or(16u);
        if (gP.relaxC.y != 0u) badTri = true;
    }
    if (badTri) {
        gVertexState[ia].or(256u);
        gVertexState[ib].or(256u);
        gVertexState[ic].or(256u);
    }
}
