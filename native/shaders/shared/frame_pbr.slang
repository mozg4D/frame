#pragma once

// Shared Frame PBR / Smart Glass / Smart SSS / AgX math module (SYNC-003).
// Compiles identically via Slang -> DXIL (SM 6.6 native DX12) and Slang -> WGSL (WebGPU).
// Formulas match index.html FramePathTracer & Viewport shaders identically.

static const float FRAME_PI     = 3.14159265358979323846f;
static const float FRAME_INV_PI = 0.31830988618379067154f;

inline float frameLuminance(float3 c) {
    return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}

// --- Exact AgX Tone Mapping with Frame's Subtle Punchy Look (matches index.html lines 14160-14198) ---
inline float3 agxDefaultContrast(float3 x) {
    float3 x2 = x * x;
    float3 x4 = x2 * x2;
    return 15.5f * x4 * x2 - 40.14f * x4 * x + 31.96f * x4
         - 6.868f * x2 * x + 0.4298f * x2 + 0.1191f * x - 0.00232f;
}

inline float3 agxToneMap(float3 color) {
    float3 c = max(color, float3(0.0f, 0.0f, 0.0f));
    // Column-vector math: transpose rows vs WGSL mat3x3f columns so mul(mat, c) is identical!
    const float3x3 inset = float3x3(
        0.842479062253094f,  0.0784335999999992f, 0.0792237451477643f,
        0.0423282422610123f, 0.878468636469772f,  0.0791661274605434f,
        0.0423756549057051f, 0.0784336f,          0.879142973793104f
    );
    const float3x3 outset = float3x3(
         1.19687900512017f,   -0.0980208811401368f, -0.0990297440797205f,
        -0.0528968517574562f,  1.15190312990417f,   -0.0989611768448433f,
        -0.0529716355144438f, -0.0980434501171241f,  1.15107367264116f
    );
    static const float minEv = -12.47393f;
    static const float maxEv =  4.026069f;
    float3 v = mul(inset, c);
    v = max(v, float3(1e-10f, 1e-10f, 1e-10f));
    v = log2(v);
    v = saturate((v - minEv) / (maxEv - minEv));
    v = agxDefaultContrast(v);
    v = mul(outset, v);
    v = saturate(v);
    // Subtle Punchy look (rich highlights & readable dark anodized metals)
    float luma = frameLuminance(v);
    v = pow(v, float3(1.02f, 1.02f, 1.02f));
    v = saturate(lerp(float3(luma, luma, luma), v, 1.07f));
    return v;
}

inline float3 frameLinearToSRGB(float3 c) {
    float3 lo = c * 12.92f;
    float3 hi = 1.055f * pow(max(c, float3(0.0031308f, 0.0031308f, 0.0031308f)), float3(1.0f / 2.4f, 1.0f / 2.4f, 1.0f / 2.4f)) - 0.055f;
    return float3(
        c.x <= 0.0031308f ? lo.x : hi.x,
        c.y <= 0.0031308f ? lo.y : hi.y,
        c.z <= 0.0031308f ? lo.z : hi.z
    );
}

inline float3 frameSrgbToLinear(float3 c) {
    float3 s = max(c, float3(0.0f, 0.0f, 0.0f));
    float3 lo = s * (1.0f / 12.92f);
    float3 hi = pow((s + 0.055f) * (1.0f / 1.055f), float3(2.4f, 2.4f, 2.4f));
    return float3(
        s.x <= 0.04045f ? lo.x : hi.x,
        s.y <= 0.04045f ? lo.y : hi.y,
        s.z <= 0.04045f ? lo.z : hi.z
    );
}

// --- Equirectangular Direction Mapping (matches index.html dirToEquirect / equirectToDir) ---
inline float2 frameDirToEquirect(float3 d) {
    float u = frac(atan2(d.z, d.x) * (0.5f * FRAME_INV_PI) + 0.5f);
    float v = acos(clamp(d.y, -1.0f, 1.0f)) * FRAME_INV_PI;
    return float2(u, v);
}

inline float3 frameEquirectToDir(float2 uv) {
    float phi = (uv.x - 0.5f) * (2.0f * FRAME_PI);
    float theta = uv.y * FRAME_PI;
    float st = sin(theta);
    return float3(cos(phi) * st, cos(theta), sin(phi) * st);
}

// --- Orthonormal Basis (Duff et al. 2017) & GGX VNDF / Cosine-Hemisphere Sampling ---
inline void frameBuildOrthonormalBasis(float3 n, out float3 t, out float3 b) {
    float s = (n.z >= 0.0f) ? 1.0f : -1.0f;
    float a = -1.0f / (s + n.z);
    float c = n.x * n.y * a;
    t = float3(1.0f + s * n.x * n.x * a, s * c, -s * n.x);
    b = float3(c, s + n.y * n.y * a, -n.y);
}

inline float3 frameSampleCosineHemisphere(float3 N, float u1, float u2, out float pdf) {
    float r = sqrt(saturate(u1));
    float phi = 2.0f * FRAME_PI * u2;
    float x = r * cos(phi);
    float y = r * sin(phi);
    float z = sqrt(max(0.0f, 1.0f - u1));
    float3 T, B;
    frameBuildOrthonormalBasis(N, T, B);
    pdf = max(z * FRAME_INV_PI, 1e-6f);
    return normalize(T * x + B * y + N * z);
}

// Dupuy & Benyoub (2023) Spherical-Cap GGX VNDF microfacet normal sampling
inline float3 frameSampleGgxVndf(float3 N, float3 V, float alpha, float u1, float u2) {
    float3 T, B;
    frameBuildOrthonormalBasis(N, T, B);
    float3 Ve = float3(dot(V, T), dot(V, B), max(dot(V, N), 1e-4f));
    float3 Vh = normalize(float3(alpha * Ve.x, alpha * Ve.y, Ve.z));
    float phi = 2.0f * FRAME_PI * u1;
    float z = (1.0f - u2) * (1.0f + Vh.z) - Vh.z;
    float sinTheta = sqrt(saturate(1.0f - z * z));
    float3 Nh = float3(sinTheta * cos(phi), sinTheta * sin(phi), z) + Vh;
    float3 Ne = normalize(float3(alpha * Nh.x, alpha * Nh.y, max(1e-6f, Nh.z)));
    return normalize(T * Ne.x + B * Ne.y + N * Ne.z);
}

// Frame's linear studio sky/ground gradient and four soft light panels (matches FramePathTracer)
inline float3 frameEvalStudioDome(float3 dir, bool includeDefaultPanels) {
    float3 d = normalize(dir);
    float3 baseDome = d.y >= 0.0f
        ? lerp(float3(0.30f, 0.31f, 0.32f), float3(0.22f, 0.27f, 0.35f), pow(d.y, 0.6f))
        : lerp(float3(0.24f, 0.24f, 0.25f), float3(0.055f, 0.058f, 0.064f), pow(-d.y, 0.55f));
    if (includeDefaultPanels) {
        const float3 dirs[4] = {
            normalize(float3(-1.0f, 0.85f, 0.2f)),
            normalize(float3(0.75f, 0.65f, -0.45f)),
            normalize(float3(0.2f, 0.72f, 0.95f)),
            normalize(float3(-0.4f, 0.35f, -0.85f))
        };
        const float3 colors[4] = {
            float3(1.05f, 1.01f, 0.95f), float3(0.92f, 0.97f, 1.06f),
            float3(1.0f, 1.0f, 1.03f), float3(0.96f, 0.98f, 1.02f)
        };
        const float sharp[4] = {32.0f, 14.0f, 18.0f, 10.0f};
        const float energy[4] = {0.95f, 0.55f, 0.62f, 0.32f};
        [unroll]
        for (uint panel = 0u; panel < 4u; ++panel) {
            float cosine = dot(d, dirs[panel]);
            if (cosine > 0.0f) {
                float q = max(0.0f, sharp[panel] * (1.0f - cosine));
                baseDome += colors[panel] * (exp(-q * q * 0.45f) * energy[panel]);
            }
        }
    }
    return baseDome;
}

// --- GGX Microfacet BRDF + Multi-Scattering Energy Compensation ---
inline float3 fresnelSchlick(float cosT, float3 f0) {
    float m  = saturate(1.0f - cosT);
    float m2 = m * m;
    return f0 + (float3(1.0f, 1.0f, 1.0f) - f0) * (m2 * m2 * m);
}

inline float fresnelDielectric(float cosI_in, float etaI, float etaT) {
    float cosI  = saturate(cosI_in);
    float ratio = etaI / max(etaT, 1e-5f);
    float sinT2 = ratio * ratio * max(0.0f, 1.0f - cosI * cosI);
    if (sinT2 >= 1.0f) return 1.0f;
    float cosT = sqrt(1.0f - sinT2);
    float rs = (etaI * cosI - etaT * cosT) / max(1e-6f, etaI * cosI + etaT * cosT);
    float rp = (etaT * cosI - etaI * cosT) / max(1e-6f, etaT * cosI + etaI * cosT);
    return 0.5f * (rs * rs + rp * rp);
}

inline float ggxD(float nh, float a2) {
    float d = nh * nh * a2 + max(0.0f, 1.0f - nh * nh);
    return a2 / max(1e-24f, FRAME_PI * d * d);
}

inline float ggxLambda(float cosT, float a2) {
    float c2 = max(1e-6f, cosT * cosT);
    return 0.5f * (sqrt(1.0f + a2 * (1.0f - c2) / c2) - 1.0f);
}

inline float ggxG1(float cosT, float a2) {
    return 1.0f / (1.0f + ggxLambda(cosT, a2));
}

inline float ggxG2(float nv, float nl, float a2) {
    return 1.0f / (1.0f + ggxLambda(nv, a2) + ggxLambda(nl, a2));
}

inline float3 ggxMultiScatterScale(float3 f0, float rough, float nv) {
    float ess = 1.0f - 0.35f * rough * (1.0f - 0.5f * nv);
    return float3(1.0f, 1.0f, 1.0f) + f0 * ((1.0f - ess) / max(0.2f, ess));
}

// --- Smart Glass Fresnel (single-interface closed solid vs double-interface thin sheet) ---
inline float evalSmartGlassFresnel(float cosT, float ior, bool frontFace, bool isClosed) {
    bool isThinGlass = !isClosed;
    float etaI = (frontFace || isThinGlass) ? 1.0f : ior;
    float etaT = (frontFace || isThinGlass) ? ior : 1.0f;
    float fDiel = fresnelDielectric(cosT, etaI, etaT);
    return isThinGlass ? ((2.0f * fDiel) / max(1e-4f, 1.0f + fDiel)) : fDiel;
}

inline float3 evalSmartGlassAbsorption(float3 baseColor, float distanceMm, float absorptionScale) {
    float3 sigma = -log(max(baseColor, float3(0.02f, 0.02f, 0.02f))) * absorptionScale;
    return exp(-sigma * max(distanceMm, 0.0f));
}

// --- Smart SSS Thin Back-Scattering & Slab Attenuation ---
struct SmartSssResult {
    float  thinWeight;
    float3 thinTint;
};

inline SmartSssResult evalSmartSssSlab(float3 baseColor, float sss, float metal, float wallDistMm, float sssRadiusMm, bool isThinOrOpen) {
    SmartSssResult r;
    float effSss = saturate(sss) * (1.0f - saturate(metal));
    if (effSss <= 0.0f) {
        r.thinWeight = 0.0f;
        r.thinTint = float3(0.0f, 0.0f, 0.0f);
        return r;
    }
    if (isThinOrOpen) {
        r.thinWeight = 0.5f * effSss;
        r.thinTint = baseColor;
        return r;
    }
    float mfp = max(0.05f, sssRadiusMm);
    float tau = max(0.0f, wallDistMm) / mfp;
    float slabPass = exp(-tau * 0.65f);
    float3 absorb = exp(-(float3(1.0f, 1.0f, 1.0f) - baseColor * 0.85f) * (tau * 0.8f));
    r.thinWeight = 0.5f * effSss * slabPass;
    r.thinTint = baseColor * absorb;
    return r;
}

// --- Unified Direct BRDF Evaluation (GGX + Multi-Scatter + Smart Glass + Smart SSS Back-Scatter) ---
struct FrameMaterialParams {
    float3 base;
    float  rough;
    float  metal;
    float  ior;
    float  transmission;
    float  sss;
    bool   isClosed;
};

inline float3 evalBrdfDirect(FrameMaterialParams m, float3 N, float3 V, float3 L) {
    float nv    = max(1e-4f, dot(N, V));
    float nlRaw = dot(N, L);
    float rough = clamp(m.rough, 0.02f, 1.0f);
    float alpha = max(0.0004f, rough * rough);
    float a2    = alpha * alpha;
    float r0    = (m.ior - 1.0f) / max(1e-4f, m.ior + 1.0f);
    float3 f0   = lerp(float3(r0 * r0, r0 * r0, r0 * r0), m.base, m.metal);
    float diffWeight = (1.0f - m.metal) * (1.0f - m.transmission);

    // Opposite-side Smart SSS thin scattering (foliage cards / translucent shells)
    if (nlRaw <= 0.0f) {
        float sssThin = 0.5f * m.sss * (1.0f - m.metal);
        if (sssThin > 0.0f && diffWeight > 0.0f) {
            float nlBack = max(0.0f, -nlRaw);
            float3 Fv = fresnelSchlick(nv, f0);
            return (float3(1.0f, 1.0f, 1.0f) - Fv) * m.base * (diffWeight * sssThin * FRAME_INV_PI * nlBack);
        }
        return float3(0.0f, 0.0f, 0.0f);
    }

    float nl = nlRaw;
    float3 H = normalize(V + L);
    float nh = max(0.0f, dot(N, H));
    float vh = max(0.0f, dot(V, H));

    float3 F = fresnelSchlick(vh, f0);
    if (m.transmission > 0.0f) {
        float fGlass = evalSmartGlassFresnel(vh, m.ior, true, m.isClosed);
        F = lerp(float3(fGlass, fGlass, fGlass), fresnelSchlick(vh, m.base), m.metal);
    }
    float D  = ggxD(nh, a2);
    float G2 = ggxG2(nv, nl, a2);
    float3 multiScale = ggxMultiScatterScale(f0, rough, nv);
    float3 spec = (F * (D * G2 / max(1e-6f, 4.0f * nv * nl))) * multiScale;

    float sssThin = 0.5f * m.sss * (1.0f - m.metal);
    float frontDiffScale = sssThin > 0.0f ? (1.0f - sssThin) : 1.0f;
    float3 diff = (float3(1.0f, 1.0f, 1.0f) - F) * m.base * (diffWeight * frontDiffScale * FRAME_INV_PI);
    return (diff + spec) * nl;
}

// --- Octahedral Normal 16-bit Signed Codec ---
inline float3 frameUnpackOctNormal16(uint packed) {
    int ix = int(packed << 16) >> 16;
    int iy = int(packed) >> 16;
    float2 o = float2(float(ix), float(iy)) * (1.0f / 32767.0f);
    float3 n = float3(o.x, o.y, 1.0f - abs(o.x) - abs(o.y));
    if (n.z < 0.0f) {
        float2 signNotZero = float2(n.x >= 0.0f ? 1.0f : -1.0f, n.y >= 0.0f ? 1.0f : -1.0f);
        n.xy = (1.0f - abs(n.yx)) * signNotZero;
    }
    return normalize(n);
}

inline uint framePackOctNormal16(float3 n) {
    float l = abs(n.x) + abs(n.y) + abs(n.z);
    float2 o = float2(0.0f, 0.0f);
    if (l > 1e-20f) {
        o = n.xy / l;
        if (n.z < 0.0f) {
            float2 signNotZero = float2(o.x >= 0.0f ? 1.0f : -1.0f, o.y >= 0.0f ? 1.0f : -1.0f);
            o = (1.0f - abs(o.yx)) * signNotZero;
        }
    }
    int ix = int(clamp(round(o.x * 32767.0f), -32767.0f, 32767.0f));
    int iy = int(clamp(round(o.y * 32767.0f), -32767.0f, 32767.0f));
    return (uint(ix) & 0xFFFFu) | ((uint(iy) & 0xFFFFu) << 16u);
}
