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
inline float4 shadeMaterialSphere(float2 uv, UiQuad q) {
    float2 p = uv * 2.0f - 1.0f;
    float r2 = dot(p, p);
    float distPx = (sqrt(max(r2, 0.0f)) - 1.0f) * 0.5f * min(q.rectPx.z - q.rectPx.x, q.rectPx.w - q.rectPx.y);
    float cov = saturate(0.5f - distPx);
    if (cov <= 0.001f) return float4(0, 0, 0, 0);

    float z = sqrt(max(1.0f - r2, 0.0f));
    float3 N = normalize(float3(p.x, -p.y, z));
    float3 V = float3(0.0f, 0.0f, 1.0f);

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
    if (q.pad2 != kInvalidVisId) {
        Texture2D<float4> albedoTex = ResourceDescriptorHeap[q.pad2];
        float2 sphereUv = float2(atan2(N.x, N.z) / (2.0f * 3.14159265f) + 0.5f, acos(clamp(N.y, -1.0f, 1.0f)) / 3.14159265f);
        float4 ts = albedoTex.Sample(gSampLinearWrap, sphereUv);
        base *= ts.rgb;
    }

    // Studio environment ramp + soft top-left studio light (matches index.html envImg & renderBaseMatToCanvas)
    float3 R = reflect(-V, N);
    float envY = saturate(R.y * 0.5f + 0.5f);
    float envRamp = lerp(0.05f, 0.72f, smoothstep(0.0f, 1.0f, envY));
    float3 keyL = normalize(float3(-0.36f, 0.44f, 0.82f));
    float3 H = normalize(keyL + V);
    float NdotL = saturate(dot(N, keyL));
    float NdotH = saturate(dot(N, H));
    float NdotV = saturate(dot(N, V));

    float f0 = pow((ior - 1.0f) / (ior + 1.0f), 2.0f);
    float fresnel = f0 + (1.0f - f0) * pow(1.0f - NdotV, 5.0f);

    float specPow = lerp(160.0f, 4.0f, pow(rough, 0.75f));
    float specNorm = lerp(1.35f, 0.14f, rough);
    float spec = pow(NdotH, specPow) * specNorm;
    float envRefl = lerp(envRamp, 0.34f, rough * 0.7f);

    float bodyAlpha = saturate(1.0f - opac);
    float3 diffuseCol = base * (1.0f - metal * (1.0f - rough * 0.25f)) * (0.28f + 0.72f * NdotL);
    float3 specTint = lerp(float3(1.0f, 1.0f, 1.0f), base, metal);
    float3 reflCol = specTint * (envRefl * lerp(fresnel * 2.2f, 1.0f, metal) + spec * (metal + (1.0f - metal) * (f0 / 0.04f)));

    // Subtle rim SSS
    float3 sssCol = base * pow(1.0f - NdotV, 2.0f) * (1.0f - metal) * sss * 0.45f;
    // Emissive
    float3 emmCol = base * emm * 1.1f;

    float3 col = (diffuseCol + sssCol + emmCol) * bodyAlpha + reflCol * lerp(bodyAlpha, 1.0f, saturate(fresnel * 2.5f + metal + opac));
    // Glass fresnel rim when transparent
    float alpha = saturate(bodyAlpha + opac * saturate(fresnel * 1.4f + spec * 0.9f));
    if (opac > 0.01f) {
        col += lerp(float3(0.75f, 0.78f, 0.82f), base, 0.3f) * pow(1.0f - NdotV, 2.6f) * opac * 0.55f;
    }

    return float4(saturate(col), alpha * cov);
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
        Texture2D<float> atlas = ResourceDescriptorHeap[gPush.atlasSrv];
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
        // Crisp RGBA SVG Icon Atlas quad
        uint texSrv = q.kindAndTex >> 8u;
        Texture2D<float4> tex = ResourceDescriptorHeap[texSrv];
        float4 ts = tex.Sample(gSampLinearClamp, pin.uv);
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
    float  dist     = sdRoundedBox(pin.pxPos - center, halfSize, r);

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
        return float4(col.rgb, col.a);
    }

    return float4(col.rgb, col.a * outerCov);
}
