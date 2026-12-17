#include "common.slang"

// Batched Native GPU UI + 3D Gizmo Vector Shader
// Single instanced DrawCall supporting:
//   kind 0: Analytic SDF Rounded Rect + Border
//   kind 1: DirectWrite ClearType R8 Glyph Atlas
//   kind 2: Analytic AA Capsule / Line Segment (uvRect = p0.xy, p1.xy; borderWidthPx = thickness)
//   kind 3: Analytic AA Filled Triangle (uvRect = a.xy, b.xy; pad0/pad1 = asuint(c.xy))
//   kind 4: Bindless Texture Swatch inside Rounded SDF Rect (SRV = kindAndTex >> 8u)
//   kind 5: RGBA SVG Icon Atlas Quad (SRV = kindAndTex >> 8u, uvRect = atlas UV, colorRgba8 = tint/opacity)
//   kind 6: Analytic HSL Gradient Bar (uvRect = hDeg, sPct, lPct, axisMode[0=H,1=S,2=L])
//   kind 7: Analytic 3D PBR Material Sphere Preview (uvRect = hDeg, sPct, lPct, opacPct; pad0=packed rough/metal/emm/sss; pad1=asuint(ior); pad2=albedoSrv)
//   kind 8: Analytic Checkerboard Rect (colorRgba8 = cellA, borderRgba8 = cellB, borderWidthPx = cellPx)

struct UiPush {
    uint  quadsSrv;
    uint  atlasSrv;
    float invWidth;
    float invHeight;
    uint  baseQuadIdx;
};
ConstantBuffer<UiPush> gPush : register(b0);

struct UiVertOut {
    float4 pos       : SV_Position;
    float2 pxPos     : TEXCOORD0;
    float2 uv        : TEXCOORD1;
    nointerpolation uint quadIdx : QUADIDX;
};

[shader("vertex")]
UiVertOut vsUiQuad(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    uint qIdx = gPush.baseQuadIdx + iid;
    StructuredBuffer<UiQuad> quads = ResourceDescriptorHeap[gPush.quadsSrv];
    UiQuad q = quads[qIdx];

    const float2 corners[6] = {
        float2(0, 0), float2(1, 0), float2(0, 1),
        float2(1, 0), float2(1, 1), float2(0, 1)
    };
    float2 c = corners[vid];
    float2 px = lerp(q.rectPx.xy, q.rectPx.zw, c);
    uint kind = q.kindAndTex & 0xFFu;
    float2 uv = (kind == 1u || kind == 4u || kind == 5u) ? lerp(q.uvRect.xy, q.uvRect.zw, c) : c;

    float2 ndc;
    ndc.x =  px.x * gPush.invWidth  * 2.0f - 1.0f;
    ndc.y = 1.0f - px.y * gPush.invHeight * 2.0f;

    UiVertOut o;
    o.pos     = float4(ndc, 0.0f, 1.0f);
    o.pxPos   = px;
    o.uv      = uv;
    o.quadIdx = qIdx;
    return o;
}

inline float sdRoundedBox(float2 p, float2 halfSize, float r) {
    float2 q = abs(p) - halfSize + r;
    return length(max(q, 0.0f)) + min(max(q.x, q.y), 0.0f) - r;
}

inline float sdSegment(float2 p, float2 a, float2 b) {
    float2 pa = p - a;
    float2 ba = b - a;
    float h = saturate(dot(pa, ba) / max(dot(ba, ba), 1e-6f));
    return length(pa - ba * h);
}

inline float sdTriangle(float2 p, float2 p0, float2 p1, float2 p2) {
    float2 e0 = p1 - p0, e1 = p2 - p1, e2 = p0 - p2;
    float2 v0 = p  - p0, v1 = p  - p1, v2 = p  - p2;
    float2 pq0 = v0 - e0 * saturate(dot(v0, e0) / max(dot(e0, e0), 1e-6f));
    float2 pq1 = v1 - e1 * saturate(dot(v1, e1) / max(dot(e1, e1), 1e-6f));
    float2 pq2 = v2 - e2 * saturate(dot(v2, e2) / max(dot(e2, e2), 1e-6f));
    float s = (e0.x * e2.y - e0.y * e2.x) >= 0.0f ? 1.0f : -1.0f;
    float2 d0 = float2(dot(pq0, pq0), s * (v0.x * e0.y - v0.y * e0.x));
    float2 d1 = float2(dot(pq1, pq1), s * (v1.x * e1.y - v1.y * e1.x));
    float2 d2 = float2(dot(pq2, pq2), s * (v2.x * e2.y - v2.y * e2.x));
    float2 d  = min(min(d0, d1), d2);
    return -sqrt(d.x) * (d.y >= 0.0f ? 1.0f : -1.0f);
}

inline float3 uiHslToSrgb(float hDeg, float sPct, float lPct) {
    float h = frac(hDeg / 360.0f) * 360.0f;
    float s = saturate(sPct * 0.01f);
    float l = saturate(lPct * 0.01f);
    float a = s * min(l, 1.0f - l);
    float3 k = fmod(float3(0.0f, 8.0f, 4.0f) + h / 30.0f, 12.0f);
    return l - a * clamp(min(k - 3.0f, 9.0f - k), -1.0f, 1.0f);
}

// Matches index.html renderBaseMatToCanvas studio sphere preview!
inline float3 sampleHtmlStudioEnv(float2 uv, float blurNorm) {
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

inline float4 shadeMaterialSphere(float2 uv, UiQuad q) {
    float2 p = uv * 2.0f - 1.0f;
    float r2 = dot(p, p);
    float distPx = (sqrt(max(r2, 0.0f)) - 1.0f) * 0.5f * min(q.rectPx.z - q.rectPx.x, q.rectPx.w - q.rectPx.y);
    float cov = saturate(0.5f - distPx);
    if (cov <= 0.001f) return float4(0, 0, 0, 0);

    float hDeg = q.uvRect.x;
    float sPct = q.uvRect.y;
    float lPct = q.uvRect.z;
    float opac = saturate(q.uvRect.w * 0.01f);

    float rough = saturate(float(q.pad0 & 0xFFu) / 255.0f);
    float metal = saturate(float((q.pad0 >> 8u) & 0xFFu) / 255.0f);
    float emm   = float((q.pad0 >> 16u) & 0xFFu) / 255.0f;
    float sss   = saturate(float((q.pad0 >> 24u) & 0xFFu) / 255.0f);
    float ior   = max(1.0f, asfloat(q.pad1));

    float3 base = uiHslToSrgb(hDeg, sPct, lPct);
    float reflection = pow((ior - 1.0f) / (ior + 1.0f), 2.0f);
    float blurNorm = pow(rough, 1.5f) * (20.0f / 53.0f);
    float bodyAlpha = saturate(1.0f - opac);

    float3 envCol = sampleHtmlStudioEnv(uv, blurNorm);
    float att = 1.0f - metal * (1.0f - rough * 0.3f);
    float3 layerCol = sqrt(max(base * 0.5f, 0.0f)) * att;
    layerCol += envCol * (2.5f * reflection + metal);
    layerCol *= 1.0f + metal * (base - 1.0f);
    if (q.pad2 != kInvalidVisId) {
        Texture2D<float4> albedoTex = ResourceDescriptorHeap[q.pad2];
        float4 ts = albedoTex.Sample(gSampLinearClamp, uv);
        layerCol *= ts.rgb;
    }
    if (emm > 0.0f) {
        layerCol += base * emm;
    }
    if (sss > 0.0f) {
        float rimT = saturate(length(p));
        layerCol += base * ((1.0f - metal) * 0.42f * sss * rimT);
    }

    bool darkBg = ((q.kindAndTex & 0x100u) != 0u);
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
        float3 rimCol = lerp(0.7f + 0.3f * base, float3(1.0f, 1.0f, 1.0f), fMid);
        float  rimW   = lerp(0.25f, 1.0f, fMid) * rimA * fMid;
        outCol += rimCol * rimW;
        outA = saturate(outA + rimW);
    }

    float specAlpha = (reflection > 0.0f || metal > 0.0f) ? 1.0f : bodyAlpha;
    if (specAlpha > 0.0f) {
        float specRad = (2.0f + 1000.0f * pow(rough, 5.0f)) / 53.0f;
        float hl = (1.0f - pow(rough, 0.2f)) * (metal + (1.0f - metal) * reflection / 0.04f);
        float dSpec = length(uv - float2(0.396f, 0.377f));
        float specW = saturate(1.0f - dSpec / max(specRad, 1e-4f));
        outCol += float3(hl, hl, hl) * (specW * specAlpha);
        outA = saturate(outA + hl * specW * specAlpha * (darkBg ? 0.0f : 0.5f));
    }

    return float4(saturate(outCol), saturate(outA) * cov);
}

[shader("pixel")]
float4 psUiQuad(UiVertOut pin) : SV_Target0 {
    StructuredBuffer<UiQuad> quads = ResourceDescriptorHeap[gPush.quadsSrv];
    UiQuad q = quads[pin.quadIdx];

    // Per-quad clip rect (for scrollable panels / Objects Browser!)
    if (pin.pxPos.x < q.clipRectPx.x || pin.pxPos.y < q.clipRectPx.y ||
        pin.pxPos.x > q.clipRectPx.z || pin.pxPos.y > q.clipRectPx.w) {
        discard;
    }

    uint kind = q.kindAndTex & 0xFFu;
    float4 fill = unpackRgba8(q.colorRgba8);

    if (kind == 1u) {
        // DirectWrite alpha-masked glyph from R8 atlas
        Texture2D<float> atlas = ResourceDescriptorHeap[NonUniformResourceIndex(q.kindAndTex >> 8u)];
        float cov = atlas.Sample(gSampPointClamp, pin.uv);
        if (cov <= 0.002f) discard;
        return float4(fill.rgb, fill.a * cov);
    }

    if (kind == 2u) {
        // Analytic AA Line / Capsule SDF (Gizmo axes, arcs, borders)
        float dist = sdSegment(pin.pxPos, q.uvRect.xy, q.uvRect.zw) - max(q.borderWidthPx * 0.5f, 0.5f);
        float cov  = saturate(0.5f - dist);
        if (cov <= 0.001f) discard;
        return float4(fill.rgb, fill.a * cov);
    }

    if (kind == 3u) {
        // Analytic AA Filled Triangle SDF (Gizmo geometry & arrowheads)
        float2 cPt = float2(asfloat(q.pad0), asfloat(q.pad1));
        float dist = sdTriangle(pin.pxPos, q.uvRect.xy, q.uvRect.zw, cPt);
        float cov  = saturate(0.5f - dist);
        if (cov <= 0.001f) discard;
        return float4(fill.rgb, fill.a * cov);
    }

    if (kind == 5u) {
        // Crisp 1:1 native DPI RGBA SVG Icon Atlas quad
        uint texSrv = q.kindAndTex >> 8u;
        Texture2D<float4> tex = ResourceDescriptorHeap[texSrv];
        float4 ts = tex.Sample(gSampPointClamp, pin.uv);
        float a = ts.a * fill.a;
        if (a <= 0.002f) discard;
        return float4(ts.rgb * fill.rgb, a);
    }

    if (kind == 7u) {
        // Analytic 3D PBR Material Sphere Preview
        float4 sp = shadeMaterialSphere(pin.uv, q);
        if (sp.a <= 0.001f) discard;
        return sp;
    }

    // Analytic SDF rounded rectangle (kind 0 = solid, kind 4 = bindless texture, kind 6 = HSL grad, kind 8 = checker)
    float2 center   = (q.rectPx.xy + q.rectPx.zw) * 0.5f;
    float2 halfSize = (q.rectPx.zw - q.rectPx.xy) * 0.5f;
    float  r        = min(q.radiusPx, min(halfSize.x, halfSize.y));
    float  effR     = ((kind == 0u) && ((q.kindAndTex & 0x100u) != 0u) && (pin.pxPos.y >= center.y)) ? 0.0f : r;
    float  dist     = sdRoundedBox(pin.pxPos - center, halfSize, effR);

    float outerCov = saturate(0.5f - dist);
    if (outerCov <= 0.001f) discard;

    float4 col = fill;
    if (kind == 4u) {
        uint texSrv = q.kindAndTex >> 8u;
        Texture2D<float4> tex = ResourceDescriptorHeap[texSrv];
        float4 ts = tex.Sample(gSampLinearClamp, pin.uv);
        col = float4(ts.rgb * fill.rgb, ts.a * fill.a);
    } else if (kind == 6u) {
        float t = saturate(pin.uv.x);
        float h = q.uvRect.x;
        float s = q.uvRect.y;
        float l = q.uvRect.z;
        int axis = int(q.uvRect.w + 0.5f);
        if (axis == 0)      h = h + (t - 0.5f) * 60.0f;
        else if (axis == 1) s = saturate((s + (t - 0.5f) * 100.0f) * 0.01f) * 100.0f;
        else                l = saturate((l + (t - 0.5f) * 50.0f) * 0.01f) * 100.0f;
        col = float4(uiHslToSrgb(h, s, l), fill.a);
    } else if (kind == 8u) {
        float cell = max(q.borderWidthPx, 4.0f);
        int2 idx = int2(floor((pin.pxPos - q.rectPx.xy) / cell));
        bool odd = ((idx.x + idx.y) & 1) != 0;
        float4 cellB = unpackRgba8(q.borderRgba8);
        col = odd ? cellB : fill;
        return float4(col.rgb, col.a * outerCov);
    }

    if (q.borderWidthPx > 0.0f) {
        float4 borderCol = unpackRgba8(q.borderRgba8);
        float innerCov = saturate(0.5f - (dist + q.borderWidthPx));
        float borderMix = saturate(outerCov - innerCov);
        col.rgb = lerp(col.rgb, borderCol.rgb, borderMix * borderCol.a / max(outerCov, 1e-4f));
        col.a   = max(col.a * innerCov, borderCol.a * borderMix);
    } else {
        col.a *= outerCov;
    }
    if (kind == 0u && q.pad0 != 0u) {
        float4 topCol = unpackRgba8(q.pad0);
        float  topThick = max(1.0f, asfloat(q.pad1));
        float  topCov = saturate(topThick - (pin.pxPos.y - q.rectPx.y) + 0.5f) * outerCov * topCol.a;
        col.rgb = lerp(col.rgb, topCol.rgb, topCov);
        col.a   = max(col.a, topCov);
    }
    return col;
}
