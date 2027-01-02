#pragma once

// Shared Frame UI SDF & LCD Subpixel Coverage Math.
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
