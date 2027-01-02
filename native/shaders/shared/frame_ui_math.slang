#pragma once
#include "shared/frame_color.h"

// Shared Frame UI SDF, LCD Subpixel Coverage & Analytic Control Math.
// Compiles identically via Slang -> DXIL (SM 6.6 native DX12) and Slang -> WGSL (WebGPU).

struct FrameUiPaint {
    float4 source;
    float4 coverage;
};

struct FrameUiBoxSdf {
    float dist;
    float dx;
};

inline float3 frameUiOrderedMask(float3 rgb, float gray, uint stripes) {
    if (stripes == 1u) return rgb;
    if (stripes == 2u) return rgb.bgr;
    return float3(gray, gray, gray);
}

// For a signed distance field the x derivative is the horizontal edge
// normal. Offset the area ramp at the RGB centers, with a chroma guard
// that keeps aligned edges and the integrated coverage unchanged.
inline float3 frameUiEdgeMask(float gray, float dx, uint stripes) {
    float limit = min(gray, 1.0f - gray);
    float d = clamp(0.24f * dx, -limit, limit);
    return frameUiOrderedMask(float3(gray + d, gray, gray - d), gray, stripes);
}

// The second output is a blend factor for this same render target. RGB
// transmittance preserves the actual selection, panel or viewport beneath.
inline FrameUiPaint frameUiPixel(float3 rgb, float3 mask, float a) {
    FrameUiPaint p;
    p.source = float4(rgb * mask, a);
    p.coverage = float4(mask, a);
    return p;
}

inline FrameUiBoxSdf frameUiRoundedBoxSdf(float2 delta, float2 halfSize, float radius) {
    float r = min(radius, min(halfSize.x, halfSize.y));
    float2 d = abs(delta) - halfSize + r;
    float2 outside = max(d, float2(0.0f, 0.0f));
    float len = length(outside);
    float sgnX = (delta.x > 0.0f) ? 1.0f : ((delta.x < 0.0f) ? -1.0f : 0.0f);
    float dx = sgnX * ((len > 0.0f) ? (outside.x / max(len, 1e-5f)) : ((d.x > d.y) ? 1.0f : 0.0f));
    FrameUiBoxSdf res;
    res.dist = len + min(max(d.x, d.y), 0.0f) - r;
    res.dx = dx;
    return res;
}

inline FrameUiPaint frameUiRoundedBoxComposite(FrameUiBoxSdf sdf, float borderWidth,
                                               float4 fill, float4 border, uint stripes) {
    float outer = saturate(0.5f - sdf.dist);
    float inner = saturate(0.5f - sdf.dist - borderWidth);
    float3 outside = frameUiEdgeMask(outer, sdf.dx, stripes);
    float3 inside  = frameUiEdgeMask(inner, sdf.dx, stripes);
    float3 fillMask = inside * fill.a;
    float3 rimMask  = (outside - inside) * border.a;
    float  alpha    = inner * fill.a + (outer - inner) * border.a;
    FrameUiPaint p;
    p.source   = float4(fill.rgb * fillMask + border.rgb * rimMask, alpha);
    p.coverage = float4(fillMask + rimMask, alpha);
    return p;
}

inline float4 frameUiHslGrad(float t, float h, float s, float l, int axis, float alpha) {
    if (axis == 0) h += (t - 0.5f) * 60.0f;
    else if (axis == 1) s = clamp(s + (t - 0.5f) * 100.0f, 0.0f, 100.0f);
    else l = clamp(l + (t - 0.5f) * 100.0f, 0.0f, 100.0f);
    return float4(frameHslToSrgb(h, s, l), alpha);
}

inline float4 frameUiChecker(float2 relPx, float cellPx, float4 cellA, float4 cellB) {
    float cell = max(cellPx, 4.0f);
    int2 idx = int2(floor(relPx / cell));
    return (((idx.x + idx.y) & 1) != 0) ? cellB : cellA;
}

// Matches index.html renderBaseMatToCanvas studio sphere preview.
inline float3 frameUiStudioEnv(float2 uv, float blurNorm) {
    float v = saturate(uv.y);
    float3 envRamp;
    if (v < 0.35f) {
        envRamp = lerp(float3(0.667f, 0.667f, 0.667f), float3(0.400f, 0.400f, 0.400f), v / 0.35f);
    } else if (v < 0.65f) {
        envRamp = lerp(float3(0.400f, 0.400f, 0.400f), float3(0.165f, 0.165f, 0.165f), (v - 0.35f) / 0.30f);
    } else {
        envRamp = lerp(float3(0.165f, 0.165f, 0.165f), float3(0.039f, 0.039f, 0.039f), (v - 0.65f) / 0.35f);
    }
    float spotRad = 0.34375f + blurNorm;
    float d = length(uv - float2(0.28125f, 0.1875f));
    float spotA = saturate(1.0f - d / max(spotRad, 1e-4f)) * 0.85f * (0.34375f / max(spotRad, 1e-4f));
    return envRamp + float3(1.0f, 1.0f, 0.961f) * spotA;
}

inline float4 frameUiMaterialSphere(float2 uv, float2 sizePx, float4 hsla, uint packedPbr,
                                    float ior, bool darkBg, bool hasAlbedo, float3 albedoRgb) {
    float2 p = uv * 2.0f - float2(1.0f, 1.0f);
    float r2 = dot(p, p);
    float distPx = (sqrt(max(r2, 0.0f)) - 1.0f) * 0.5f * min(sizePx.x, sizePx.y);
    float cov = saturate(0.5f - distPx);
    if (cov <= 0.001f) return float4(0.0f, 0.0f, 0.0f, 0.0f);

    float hDeg = hsla.x;
    float sPct = hsla.y;
    float lPct = hsla.z;
    float opac = saturate(hsla.w * 0.01f);

    float rough = saturate(float(packedPbr & 0xFFu) / 255.0f);
    float metal = saturate(float((packedPbr >> 8u) & 0xFFu) / 255.0f);
    float emm   = float((packedPbr >> 16u) & 0xFFu) / 255.0f;
    float sss   = saturate(float((packedPbr >> 24u) & 0xFFu) / 255.0f);
    float safeIor = max(1.0f, ior);

    float3 base = frameHslToSrgb(hDeg, sPct, lPct);
    float f0Sqrt = (safeIor - 1.0f) / (safeIor + 1.0f);
    float reflection = f0Sqrt * f0Sqrt;
    float blurNorm = (rough * sqrt(rough)) * (20.0f / 53.0f);
    float bodyAlpha = saturate(1.0f - opac);

    float3 envCol = frameUiStudioEnv(uv, blurNorm);
    float att = 1.0f - metal * (1.0f - rough * 0.3f);
    float3 layerCol = sqrt(max(base * 0.5f, float3(0.0f, 0.0f, 0.0f))) * att;
    layerCol += envCol * (2.5f * reflection + metal);
    layerCol *= float3(1.0f, 1.0f, 1.0f) + metal * (base - float3(1.0f, 1.0f, 1.0f));
    if (hasAlbedo) {
        layerCol *= albedoRgb;
    }
    if (emm > 0.0f) {
        layerCol += base * emm;
    }
    if (sss > 0.0f) {
        float rimT = saturate(length(p));
        layerCol += base * ((1.0f - metal) * 0.42f * sss * rimT);
    }

    float3 outCol = darkBg ? float3(0.149f, 0.149f, 0.149f) : float3(0.0f, 0.0f, 0.0f);
    float  outA   = darkBg ? 1.0f : 0.0f;
    outCol = outCol * (1.0f - bodyAlpha) + saturate(layerCol) * bodyAlpha;
    outA   = outA + bodyAlpha * (1.0f - outA);

    if (opac > 0.0f && (reflection > 0.0f || metal > 0.0f)) {
        float glassReflect = opac * (metal + (1.0f - metal) * min(1.5f, reflection / 0.04f));
        float envA = min(1.0f, opac * 0.85f);
        outCol += envCol * (1.8f * reflection + metal * 0.8f) * envA;
        outA = saturate(outA + envA * 0.35f);

        float radDist = length(p);
        float rimA = min(0.85f, glassReflect * (0.55f - 0.30f * rough));
        float fMid = smoothstep(0.4f, 1.0f, radDist);
        float3 rimCol = lerp(float3(0.7f, 0.7f, 0.7f) + 0.3f * base, float3(1.0f, 1.0f, 1.0f), fMid);
        float  rimW   = lerp(0.25f, 1.0f, fMid) * rimA * fMid;
        outCol += rimCol * rimW;
        outA = saturate(outA + rimW);
    }

    float specAlpha = (reflection > 0.0f || metal > 0.0f) ? 1.0f : bodyAlpha;
    if (specAlpha > 0.0f) {
        float rough2 = rough * rough;
        float rough5 = rough2 * rough2 * rough;
        float specRad = (2.0f + 1000.0f * rough5) / 53.0f;
        float rough02 = (rough > 0.0f) ? pow(rough, 0.2f) : 0.0f;
        float hl = (1.0f - rough02) * (metal + (1.0f - metal) * reflection / 0.04f);
        float dSpec = length(uv - float2(0.396f, 0.377f));
        float specW = saturate(1.0f - dSpec / max(specRad, 1e-4f));
        outCol += float3(hl, hl, hl) * (specW * specAlpha);
        outA = saturate(outA + hl * specW * specAlpha * (darkBg ? 0.0f : 0.5f));
    }

    return float4(saturate(outCol), saturate(outA) * cov);
}
