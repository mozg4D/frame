#pragma once

// Shared Frame GPU Surface Curvature math module (SYNC-003).
// Compiles identically via Slang -> DXIL (SM 6.6 native DX12) and Slang -> WGSL (WebGPU).
// Formulas match index.html frame-surface-wgsl & CURV_TRIII_WGSL identically.

inline float3 curvDecodeOct(float2 e) {
    float3 v = float3(e.x, e.y, 1.0f - abs(e.x) - abs(e.y));
    float t = max(-v.z, 0.0f);
    v.x += (v.x >= 0.0f) ? -t : t;
    v.y += (v.y >= 0.0f) ? -t : t;
    return normalize(v);
}

inline float3 curvTangentU(float3 n) {
    float3 a = abs(n);
    float3 t = float3(0.0f, 0.0f, 0.0f);
    if (a.x <= a.y && a.x <= a.z)      t = float3(0.0f, n.z, -n.y);
    else if (a.y <= a.z)               t = float3(-n.z, 0.0f, n.x);
    else                               t = float3(n.y, -n.x, 0.0f);
    float l = length(t);
    return (l > 1e-12f) ? (t / l) : float3(1.0f, 0.0f, 0.0f);
}

inline float3 curvRotateTo(float3 x, float3 fromN, float3 toN) {
    float c = dot(fromN, toN);
    if (c > -0.9995f) return x - (dot(x, toN) / (1.0f + c)) * (fromN + toN);
    return -x;
}

struct CurvTriII {
    uint   valid;
    float  e;
    float  f;
    float  g;
    float3 uT;
    float3 vT;
    float3 nT;
    float  a2;
    float  qShape;
};

// Rusinkiewicz / Weingarten per-triangle second fundamental form (flipped-normal invariant).
inline CurvTriII curvTriII(float3 p0, float3 p1, float3 p2,
                           float3 n0, float3 n1, float3 n2,
                           float minArea2, float smoothFlag) {
    CurvTriII zeroOut;
    zeroOut.valid = 0u; zeroOut.e = 0.0f; zeroOut.f = 0.0f; zeroOut.g = 0.0f;
    zeroOut.uT = float3(0.0f, 0.0f, 0.0f); zeroOut.vT = float3(0.0f, 0.0f, 0.0f);
    zeroOut.nT = float3(0.0f, 0.0f, 0.0f); zeroOut.a2 = 0.0f; zeroOut.qShape = 0.0f;

    float3 e0 = p2 - p1;
    float3 e1 = p0 - p2;
    float3 e2 = p1 - p0;
    float3 nRaw = cross(p1 - p0, p2 - p0);
    float a2 = length(nRaw);
    float l0 = dot(e0, e0);
    float l1 = dot(e1, e1);
    float l2 = dot(e2, e2);
    float maxL2 = max(l0, max(l1, l2));
    float minL2 = min(l0, min(l1, l2));
    if (!(a2 > minArea2) || !(a2 > 5e-3f * maxL2) || !(minL2 > 1e-6f * maxL2)) {
        return zeroOut;
    }

    float3 nT = nRaw / a2;
    float ratio = a2 / maxL2;
    float qShape = smoothstep(0.005f, 0.08f, ratio);

    float3 an0 = dot(n0, nT) < 0.0f ? -n0 : n0;
    float3 an1 = dot(n1, nT) < 0.0f ? -n1 : n1;
    float3 an2 = dot(n2, nT) < 0.0f ? -n2 : n2;

    float cLo = smoothFlag > 0.0f ? lerp(0.88f, 0.74f, qShape) : lerp(0.94f, 0.86f, qShape);
    float cHi = smoothFlag > 0.0f ? lerp(0.95f, 0.84f, qShape) : lerp(0.985f, 0.94f, qShape);
    an0 = normalize(lerp(nT, an0, smoothstep(cLo, cHi, dot(an0, nT))));
    an1 = normalize(lerp(nT, an1, smoothstep(cLo, cHi, dot(an1, nT))));
    an2 = normalize(lerp(nT, an2, smoothstep(cLo, cHi, dot(an2, nT))));

    float3 dn0 = an2 - an1;
    float3 dn1 = an0 - an2;
    float3 dn2 = an1 - an0;

    float3 longE = e0;
    if (l1 > l0 && l1 >= l2) longE = e1;
    else if (l2 > l0 && l2 > l1) longE = e2;
    float longLen = length(longE);
    if (!(longLen > 1e-20f)) return zeroOut;

    float3 uT = longE / longLen;
    float3 vT = cross(nT, uT);
    float dnMax = max(dot(dn0, dn0), max(dot(dn1, dn1), dot(dn2, dn2)));
    if (dnMax < 1e-8f) {
        CurvTriII flatOut = zeroOut;
        flatOut.valid = 1u; flatOut.uT = uT; flatOut.vT = vT; flatOut.nT = nT;
        flatOut.a2 = a2; flatOut.qShape = qShape;
        return flatOut;
    }

    float3 es[3]  = {e0, e1, e2};
    float3 dns[3] = {dn0, dn1, dn2};
    float m00 = 0.0f, m01 = 0.0f, m22 = 0.0f;
    float r0  = 0.0f, r1  = 0.0f, r2  = 0.0f;
    [unroll]
    for (int i = 0; i < 3; ++i) {
        float el = length(es[i]);
        if (el > 1e-20f) {
            float invL = 1.0f / el;
            float a = dot(es[i], uT) * invL;
            float b = dot(es[i], vT) * invL;
            float c = dot(dns[i], uT) * invL;
            float d = dot(dns[i], vT) * invL;
            m00 += a * a; m01 += a * b; m22 += b * b;
            r0  += a * c; r1  += b * c + a * d; r2 += b * d;
        }
    }
    float D = m00 * m22 - m01 * m01;
    float m11 = m00 + m22;
    if (!(D > 0.015f * m00 * m00) || !(m00 > 1e-12f) || !(m22 > 0.02f * m00)) return zeroOut;

    float qCond = smoothstep(0.015f, 0.08f, D / (m00 * m00));
    float x1 = (m00 * m22 * r1 - m01 * (m22 * r0 + m00 * r2)) / (m11 * D);
    float x0 = (r0 - m01 * x1) / m00;
    float x2 = (r2 - m01 * x1) / m22;
    if (!(abs(x0) < 1e9f && abs(x1) < 1e9f && abs(x2) < 1e9f)) return zeroOut;

    CurvTriII res;
    res.valid = 1u; res.e = x0; res.f = x1; res.g = x2;
    res.uT = uT; res.vT = vT; res.nT = nT; res.a2 = a2; res.qShape = qShape * qCond;
    return res;
}

inline float3 curvEigen2(float a, float b, float c) {
    float H = 0.5f * (a + c);
    float d = 0.5f * (a - c);
    float r = sqrt(d * d + b * b);
    float phi = (r > 1e-20f) ? (0.5f * atan2(b, d)) : 0.0f;
    return float3(H + r, H - r, phi);
}

// Exact analytical affine transformation of principal curvatures (matches index.html curvTransformMetrics).
// Returns float2(maxPrincipal = max(|kp1|,|kp2|), gaussianRoot = sqrt(|K|)).
inline float2 curvTransformMetrics(float k1, float k2, float phi, float3 localN,
                                   float3 a0, float3 a1, float3 a2,
                                   float3 n0, float3 n1, float3 n2) {
    float3 u0 = curvTangentU(localN);
    float3 v0 = cross(localN, u0);
    float cp = cos(phi);
    float sp = sin(phi);
    float3 d1 = u0 * cp + v0 * sp;
    float3 d2 = -u0 * sp + v0 * cp;
    float3 t1 = a0 * d1.x + a1 * d1.y + a2 * d1.z;
    float3 t2 = a0 * d2.x + a1 * d2.y + a2 * d2.z;
    float3 nw = n0 * localN.x + n1 * localN.y + n2 * localN.z;
    float nwLen = length(nw);
    float g11 = dot(t1, t1);
    float g12 = dot(t1, t2);
    float g22 = dot(t2, t2);
    float detG = g11 * g22 - g12 * g12;
    if (!(detG > 1e-30f) || !(nwLen > 1e-20f)) return float2(0.0f, 0.0f);
    float s = 1.0f / nwLen;
    float invD = 1.0f / detG;
    float K = (s * s * k1 * k2) * invD;
    float H = 0.5f * s * (k1 * g22 + k2 * g11) * invD;
    float disc = sqrt(max(0.0f, H * H - K));
    float kp1 = H + disc;
    float kp2 = H - disc;
    return float2(max(abs(kp1), abs(kp2)), sqrt(abs(K)));
}

inline float3 curvHeatmap(float t) {
    float u = saturate(t);
    const float3 cold = float3(0.13f, 0.22f, 0.30f);
    const float3 mid  = float3(0.12f, 0.72f, 0.66f);
    const float3 hot  = float3(1.00f, 0.37f, 0.16f);
    return (u > 0.5f) ? lerp(mid, hot, 2.0f * u - 1.0f) : lerp(cold, mid, 2.0f * u);
}
