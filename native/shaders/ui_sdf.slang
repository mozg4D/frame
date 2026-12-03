#include "common.slang"

// Batched Native GPU UI Shader (Yoga CSS Flexbox + DirectWrite Glyph Atlas + Analytic SDF Rounded Rects)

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

    // Two triangles per quad (6 vertices)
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
        // DirectWrite alpha-masked glyph from R8 atlas (crisp physical-pixel text!)
        Texture2D<float> atlas = ResourceDescriptorHeap[gPush.atlasSrv];
        float cov = atlas.Sample(gSampPointClamp, pin.uv);
        if (cov <= 0.002f) discard;
        return float4(fill.rgb, fill.a * cov);
    }

    // Analytic SDF rounded rectangle + optional crisp 1px/Npx border
    float2 center   = (q.rectPx.xy + q.rectPx.zw) * 0.5f;
    float2 halfSize = (q.rectPx.zw - q.rectPx.xy) * 0.5f;
    float  r        = min(q.radiusPx, min(halfSize.x, halfSize.y));
    float  dist     = sdRoundedBox(pin.pxPos - center, halfSize, r);

    float outerCov = saturate(0.5f - dist);
    if (outerCov <= 0.001f) discard;

    float4 col = fill;
    if (q.borderWidthPx > 0.0f) {
        float4 borderCol = unpackRgba8(q.borderRgba8);
        float innerCov = saturate(0.5f - (dist + q.borderWidthPx));
        float borderMix = saturate(outerCov - innerCov);
        col.rgb = lerp(fill.rgb, borderCol.rgb, borderMix * borderCol.a / max(outerCov, 1e-4f));
        col.a   = max(fill.a * innerCov, borderCol.a * borderMix);
        return float4(col.rgb, col.a);
    }

    return float4(col.rgb, col.a * outerCov);
}
