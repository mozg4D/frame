#pragma once
#include "shared/frame_color.h"

// Shared Frame Viewport / Triplanar / Wireframe / Line Tint / Grid / Dither math (Phase 4).
// Compiles identically via Slang -> DXIL (SM 6.6 native DX12) and Slang -> WGSL (WebGPU).
// Formulas match index.html viewport shaders & overlays 1:1.

static const uint   kFrameViewportBgU8     = 16u;
static const float  kFrameViewportBgSrgb   = 16.0f / 255.0f;
static const float  kFrameOrthoMinorShade  = 0.19f * (20.0f / 29.0f);

// Viewport lighting has no privileged winding. Keep the authored normal
// untouched for geometric operations, texture projection and refraction.
inline float3 frameVisibleNormal(float3 normal, float3 toEye) {
    return dot(normal, toEye) < 0.0f ? -normal : normal;
}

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

// --- Analytical Studio Viewport Lighting (shared by DX12 VisBuf & WebGPU Cubemap Baker) ---
inline float frameStudioHorizon(float ny, float rough, bool isDiffuse, float sss) {
    float y = isDiffuse ? (ny * 0.65f * (1.0f - sss)) : (ny * (1.0f - rough * 0.5f));
    return 0.1475f + 0.1125f * y;
}

inline float frameStudioDiffuseLobe(float cosine, float sss) {
    return (cosine * (1.0f - sss) + sqrt(cosine * cosine + 0.0025f)) * 0.15915494f;
}

inline float frameStudioSpecularLobe(float cosine, float sharpness, float rough) {
    float spread = rough * rough;
    float sharp = 1.0f / (1.0f / sharpness + spread * spread * 2.0f);
    float q = max(0.0f, sharp * (1.0f - cosine));
    float flat2 = (q * 0.9064025f) * (q * 0.9064025f);
    return lerp(exp(-flat2 * flat2), exp(-q), smoothstep(0.0f, 0.7f, rough)) * sharp * 0.15915494f;
}

// --- Viewport Split-Sum EnvBRDF Fit (Lazarov) & Studio Glass Specular ---
inline float3 frameViewportEnvBrdf(float3 f0, float rough, float nv) {
    float4 fit = rough * float4(-1.0f, -0.0275f, -0.572f, 0.022f) + float4(1.0f, 0.0425f, 1.04f, -0.04f);
    float a = min(fit.x * fit.x, exp2(-9.28f * saturate(nv))) * fit.x + fit.y;
    float2 ab = float2(-1.04f, 1.04f) * a + fit.zw;
    return max(float3(0.0f, 0.0f, 0.0f), f0 * ab.x + ab.y);
}

inline float3 frameStudioGlassSpecular(float3 specLin, float ao) {
    return max(float3(0.0f, 0.0f, 0.0f),
               sqrt(max(specLin * ao + float3(0.04f, 0.04f, 0.04f), float3(0.0f, 0.0f, 0.0f))) - float3(0.2f, 0.2f, 0.2f));
}

// --- Albedo-Adaptive Plain Polygon Wireframe Modulation (matches index.html polygonWireLayer) ---
inline float frameWireEdgeCoverage(float3 distPx) {
    return saturate(2.5f - 2.0f * min(distPx.x, min(distPx.y, distPx.z)));
}

inline float frameWireStrokeStrength(float3 distPx, float frequency) {
    float coverage = frameWireEdgeCoverage(distPx);
    if (coverage <= 0.0f) return 0.0f;
    return coverage * (1.0f - 0.55f * saturate(1.5f * frequency - 0.5f));
}

inline float3 frameModulateWireStroke(float3 col, float3 distPx, float frequency, bool lightWire, float luma) {
    float strength = frameWireStrokeStrength(distPx, frequency);
    if (strength <= 0.0f) return col;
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

// DX12 has an instance ID and a decoded base color. The PWA supplies
// authored HSL and a stable occurrence key to the same tint function.
inline float3 frameUnshadedLineTint(float3 baseSrgb, uint entitySeed) {
    return framePartTint(frameSrgbToHsl(baseSrgb.r, baseSrgb.g, baseSrgb.b), (entitySeed + 1u) * 2654435761u);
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

// --- Exact Zero-Z-Bias Line-Over-Surface Visibility Certification ---
inline bool frameLineIncidentTriangle(float3 x, float3 y, float3 z, float3 a, float3 b, bool fan) {
    bool atA = all(a == x) || all(a == y) || all(a == z);
    bool atB = all(b == x) || all(b == y) || all(b == z);
    if (atA && atB) return true;
    if (!fan || (!atA && !atB)) return false;
    float3 origin    = atA ? a : b;
    float3 direction = (atA ? b : a) - origin;
    float3 u = x - origin;
    float3 v = y - origin;
    if (all(u == float3(0.0f, 0.0f, 0.0f))) u = z - origin;
    else if (all(v == float3(0.0f, 0.0f, 0.0f))) v = z - origin;
    float3 terms = abs(u.yzx * v.zxy) + abs(u.zxy * v.yzx);
    float  err   = dot(abs(direction), terms) * (8.0f / 8388608.0f);
    return abs(dot(direction, cross(u, v))) <= err;
}

inline bool frameLinePointOnPlane(float4 plane, float3 p) {
    float dist = dot(plane.xyz, p) + plane.w;
    float err  = (dot(abs(plane.xyz), abs(p)) + abs(plane.w)) * (8.0f / 8388608.0f);
    return abs(dist) <= err;
}

inline bool frameLineEndpointsOnPlane(float4 plane, float3 a, float3 b) {
    return frameLinePointOnPlane(plane, a) && frameLinePointOnPlane(plane, b);
}

// Returns 1 if strictly on camera side of plane, -1 if strictly behind, 0 if coplanar within Float32 roundoff.
inline int frameLinePlaneSide(float4 plane, float3 p, float camSide) {
    float side = dot(plane.xyz, p) + plane.w;
    float err  = (dot(abs(plane.xyz), abs(p)) + abs(plane.w)) * (8.0f / 8388608.0f);
    if (abs(side) > err) {
        return (side * camSide) > 0.0f ? 1 : -1;
    }
    return 0;
}
