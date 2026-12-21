#pragma once

// Shared Frame Viewport / Triplanar / Wireframe / Line Tint / Grid / Dither math (Phase 4).
// Compiles identically via Slang -> DXIL (SM 6.6 native DX12) and Slang -> WGSL (WebGPU).
// Formulas match index.html viewport shaders & overlays 1:1.

static const uint   kFrameViewportBgU8     = 16u;
static const float  kFrameViewportBgSrgb   = 16.0f / 255.0f;
static const float3 kFrameSurfaceCageColor = float3(0.18095f, 0.3542f, 0.4158f);
static const float  kFrameOrthoMinorShade  = 0.19f * (20.0f / 29.0f);
static const float  kFrameOrthoMajorShade  = 0.28f * (20.0f / 29.0f);

// --- Cubic Triplanar Projection & Tangent-Space Normal Perturbation ---
inline float3 frameCubeWeights(float3 n) {
    float3 a = abs(normalize(n));
    float m = max(a.x, max(a.y, a.z));
    float3 w = smoothstep(float3(m - 0.025f, m - 0.025f, m - 0.025f), float3(m, m, m), a);
    return w / max(w.x + w.y + w.z, 1e-6f);
}

inline float2 frameCubeAxisUV(float3 p, float3 n, uint axis) {
    if (axis == 0u) return float2(n.x < 0.0f ? p.z : -p.z, -p.y) + 0.5f;
    if (axis == 1u) return float2(p.x, n.y < 0.0f ? -p.z : p.z) + 0.5f;
    return float2(n.z < 0.0f ? -p.x : p.x, -p.y) + 0.5f;
}

inline float2 frameCubeAxisUVDeriv(float3 dp, float3 n, uint axis) {
    if (axis == 0u) return float2(n.x < 0.0f ? dp.z : -dp.z, -dp.y);
    if (axis == 1u) return float2(dp.x, n.y < 0.0f ? -dp.z : dp.z);
    return float2(n.z < 0.0f ? -dp.x : dp.x, -dp.y);
}

inline float frameMapChannel(float4 s, uint ch) {
    if (ch == 0u) return s.r;
    if (ch == 1u) return s.g;
    if (ch == 2u) return s.b;
    if (ch == 3u) return s.a;
    return dot(s.rgb, float3(0.299f, 0.587f, 0.114f)) * s.a;
}

inline float3 framePerturbWorldNormal(float3 N, float3 pDdx, float3 pDdy,
                                      float2 uvDdx, float2 uvDdy,
                                      float3 q, float strength) {
    float det = uvDdx.x * uvDdy.y - uvDdx.y * uvDdy.x;
    if (abs(det) < 1e-12f) return N;
    float invDet = 1.0f / det;
    float3 t = (pDdx * uvDdy.y - pDdy * uvDdx.y) * invDet;
    float3 b = (pDdy * uvDdx.x - pDdx * uvDdy.x) * invDet;
    float3 tang = t - N * dot(N, t);
    if (dot(tang, tang) < 1e-20f) return N;
    float3 T = normalize(tang);
    float3 crossNT = cross(N, T);
    float3 B = crossNT * (dot(crossNT, b) > 0.0f ? 1.0f : -1.0f);
    return normalize(T * (q.x * strength) + B * (q.y * strength) + N * max(0.05f, q.z));
}

// --- Interleaved Gradient Noise (Jimenez 2014) & 8-bit Anti-Banding Display Dither ---
inline float frameIgn(uint2 px, uint frameIdx) {
    float2 p = float2(px) + 0.5f + float(frameIdx & 63u) * float2(5.588238f, 3.141592f);
    return frac(52.9829189f * frac(dot(p, float2(0.06711056f, 0.00583715f))));
}

inline float3 frameApplyDisplayDither8(float3 col, uint2 px) {
    float d = (frameIgn(px, 0u) - 0.5f) * (0.75f / 255.0f);
    return saturate(col + float3(d, d, d));
}

// --- Albedo-Adaptive Plain Polygon Wireframe Modulation (matches index.html polygonWireLayer) ---
inline float3 frameModulateWireStroke(float3 col, float3 distPx, float frequency, bool lightWire, float luma) {
    float coverage = saturate(2.5f - 2.0f * min(distPx.x, min(distPx.y, distPx.z)));
    if (coverage <= 0.0f) return col;
    float strength = coverage * (1.0f - 0.55f * saturate(1.5f * frequency - 0.5f));
    float3 display = saturate(col);
    float  ink     = lightWire ? 1.0f : 0.0f;
    float  amount  = (0.073f + 0.035f * luma) / max(abs(ink - luma), 0.2f);
    float3 stroke  = lerp(display, float3(ink, ink, ink), amount);
    return lerp(col, stroke, strength);
}

inline float3 frameApplyPlainWireStroke(float3 col, float3 unlitAlbedo, float3 distPx, float3 span) {
    const float3 kWireLuma = float3(0.2126f, 0.7152f, 0.0722f);
    float frequency = max(span.x, max(span.y, span.z));
    bool  lightWire = dot(unlitAlbedo, kWireLuma) < 0.09f;
    float luma      = dot(saturate(col), kWireLuma);
    return frameModulateWireStroke(col, distPx, frequency, lightWire, luma);
}

// --- Unshaded Line Part Tint (matches index.html unshadedLineColor) ---
inline float3 frameHslHueToRgb(float hueDeg) {
    float h = frac(hueDeg * (1.0f / 360.0f)) * 6.0f;
    float m2 = h - 2.0f * floor(h * 0.5f);
    float x = 1.0f - abs(m2 - 1.0f);
    if (h < 1.0f) return float3(1.0f, x, 0.0f);
    if (h < 2.0f) return float3(x, 1.0f, 0.0f);
    if (h < 3.0f) return float3(0.0f, 1.0f, x);
    if (h < 4.0f) return float3(0.0f, x, 1.0f);
    if (h < 5.0f) return float3(x, 0.0f, 1.0f);
    return float3(1.0f, 0.0f, x);
}

inline float3 frameUnshadedLineTint(float3 baseSrgb, uint entitySeed) {
    float cMax = max(baseSrgb.r, max(baseSrgb.g, baseSrgb.b));
    float cMin = min(baseSrgb.r, min(baseSrgb.g, baseSrgb.b));
    float delta = cMax - cMin;
    float hue = 0.0f;
    if (delta > 0.04f) {
        if (cMax == baseSrgb.r) {
            float raw = (baseSrgb.g - baseSrgb.b) / delta + 6.0f;
            hue = 60.0f * (raw - 6.0f * floor(raw * (1.0f / 6.0f)));
        } else if (cMax == baseSrgb.g) {
            hue = 60.0f * ((baseSrgb.b - baseSrgb.r) / delta + 2.0f);
        } else {
            hue = 60.0f * ((baseSrgb.r - baseSrgb.g) / delta + 4.0f);
        }
    } else {
        uint seed = (entitySeed + 1u) * 2654435761u;
        seed = (seed ^ (seed >> 16u)) * 0x85ebca6bu;
        hue = float((seed ^ (seed >> 13u)) % 360u);
    }
    float3 rgb = frameHslHueToRgb(hue);
    const float kTargetLuma = kFrameOrthoMajorShade + 0.09f;
    const float kSpread = 0.14f;
    float base = kTargetLuma - kSpread * dot(rgb, float3(0.2126f, 0.7152f, 0.0722f));
    return saturate(float3(base, base, base) + rgb * kSpread);
}

inline float3 frameSelectedLineTint(float3 c) {
    float l = dot(c, float3(0.2126f, 0.7152f, 0.0722f));
    return saturate(float3(l + 0.28f, l + 0.28f, l + 0.28f) + (c - float3(l, l, l)) * 2.4f);
}

// --- Analytic Orthographic CAD World Grid + Positive 1m RGB Axes (matches index.html orthoGridData) ---
inline float frameOrthoGridMajorStep(float pxWorldCss) {
    float majorExp = ceil(log(max(120.0f * pxWorldCss, 1e-9f)) * 0.4342944819032518f);
    return pow(10.0f, majorExp);
}

inline float3 frameOrthoGridBlend(float3 baseColor, float2 coord2, float pxWorld, float pxWorldCss, uint viewKind) {
    float majorStep = frameOrthoGridMajorStep(pxWorldCss);
    float minorStep = majorStep * 0.1f;

    float2 gMin = abs(frac(coord2 / minorStep + 0.5f) - 0.5f) * (minorStep / max(pxWorld, 1e-9f));
    float  lMin = 1.0f - saturate(min(gMin.x, gMin.y));
    float2 gMaj = abs(frac(coord2 / majorStep + 0.5f) - 0.5f) * (majorStep / max(pxWorld, 1e-9f));
    float  lMaj = 1.0f - saturate(min(gMaj.x, gMaj.y));

    float3 col = lerp(baseColor, float3(kFrameOrthoMinorShade, kFrameOrthoMinorShade, kFrameOrthoMinorShade), lMin);
    col = lerp(col, float3(kFrameOrthoMajorShade, kFrameOrthoMajorShade, kFrameOrthoMajorShade), lMaj);

    float axA = (coord2.x >= 0.0f && coord2.x <= 1.0f) ? (1.0f - saturate(abs(coord2.y) / (pxWorld * 1.15f))) : 0.0f;
    float axB = (coord2.y >= 0.0f && coord2.y <= 1.0f) ? (1.0f - saturate(abs(coord2.x) / (pxWorld * 1.15f))) : 0.0f;
    float3 colA = (viewKind == 2u) ? float3(0.24f, 0.38f, 0.60f) : float3(0.60f, 0.23f, 0.23f);
    float3 colB = (viewKind == 1u) ? float3(0.24f, 0.38f, 0.60f) : float3(0.23f, 0.48f, 0.28f);
    col = lerp(col, colA, axA * 0.85f);
    return lerp(col, colB, axB * 0.85f);
}
