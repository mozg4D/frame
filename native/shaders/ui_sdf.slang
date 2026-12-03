#include "common.slang"

// Batched Native GPU UI + 3D Gizmo Vector Shader
// Single instanced DrawCall supporting:
//   kind 0: Analytic SDF Rounded Rect + Border
//   kind 1: DirectWrite ClearType R8 Glyph Atlas
//   kind 2: Analytic AA Capsule / Line Segment (uvRect = p0.xy, p1.xy; borderWidthPx = thickness)
//   kind 3: Analytic AA Filled Triangle (uvRect = a.xy, b.xy; pad0/pad1 = asuint(c.xy))
//   kind 4: Bindless Texture Swatch inside Rounded SDF Rect (SRV = kindAndTex >> 8u)

struct UiPush {
    uint  quadsSrv;
    uint  atlasSrv;
    float invWidth;
    float invHeight;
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
    StructuredBuffer<UiQuad> quads = ResourceDescriptorHeap[gPush.quadsSrv];
    UiQuad q = quads[iid];

    const float2 corners[6] = {
        float2(0, 0), float2(1, 0), float2(0, 1),
        float2(1, 0), float2(1, 1), float2(0, 1)
    };
    float2 c = corners[vid];
    float2 px = lerp(q.rectPx.xy, q.rectPx.zw, c);
    float2 uv = lerp(q.uvRect.xy, q.uvRect.zw, c);

    float2 ndc;
    ndc.x =  px.x * gPush.invWidth  * 2.0f - 1.0f;
    ndc.y = 1.0f - px.y * gPush.invHeight * 2.0f;

    UiVertOut o;
    o.pos     = float4(ndc, 0.0f, 1.0f);
    o.pxPos   = px;
    o.uv      = uv;
    o.quadIdx = iid;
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
        // Analytic AA Filled Triangle SDF (Gizmo arrowheads & plane quads)
        float2 cPt = float2(asfloat(q.pad0), asfloat(q.pad1));
        float dist = sdTriangle(pin.pxPos, q.uvRect.xy, q.uvRect.zw, cPt);
        float cov  = saturate(0.5f - dist);
        if (cov <= 0.001f) discard;
        return float4(fill.rgb, fill.a * cov);
    }

    // Analytic SDF rounded rectangle (kind 0 = solid, kind 4 = bindless texture swatch!)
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
        col = float4(ts.rgb, fill.a);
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
