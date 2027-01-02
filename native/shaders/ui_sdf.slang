#include "common.slang"
#include "shared/frame_ui_math.slang"

// Batched Native GPU UI + 3D Gizmo Vector Shader
// Single instanced DrawCall supporting:
//   kind 0: Analytic SDF Rounded Rect + Border
//   kind 1: Frame RGB and grayscale glyph coverage
//   kind 2: Analytic AA Capsule / Line Segment (uvRect = p0.xy, p1.xy; borderWidthPx = thickness)
//   kind 3: Analytic AA Filled Triangle (uvRect = a.xy, b.xy; pad0/pad1 = asuint(c.xy))
//   kind 4: Bindless Texture Swatch inside Rounded SDF Rect (SRV = kindAndTex >> 8u)
//   kind 5: RGBA SVG Icon Atlas Quad (SRV = kindAndTex >> 8u, uvRect = atlas UV, colorRgba8 = tint/opacity)
//   kind 6: Analytic HSL Gradient Bar (uvRect = hDeg, sPct, lPct, axisMode[0=H,1=S,2=L])
//   kind 7: Analytic 3D PBR Material Sphere Preview (uvRect = hDeg, sPct, lPct, opacPct; pad0=packed rough/metal/emm/sss; pad1=asuint(ior); pad2=albedoSrv)
//   kind 8: Analytic Checkerboard Rect (colorRgba8 = cellA, borderRgba8 = cellB, borderWidthPx = cellPx)

struct UiPush {
    uint  quadsSrv;
    uint  stripes;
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

// Analytic HSL gradient, checkerboard, studio env and 3D PBR material sphere helpers
// live in shared/frame_ui_math.slang (shared by DX12 SM 6.6 and WebGPU WGSL).

struct UiPixel {
    float4 source : SV_Target0;
    float4 coverage : SV_Target1;
};

// Shared UI SDF & LCD subpixel helpers delegated to shared/frame_ui_math.slang.
UiPixel uiPixel(float3 rgb, float3 mask, float a) {
    FrameUiPaint f = frameUiPixel(rgb, mask, a);
    UiPixel p;
    p.source = f.source;
    p.coverage = f.coverage;
    return p;
}

float3 orderedMask(float3 rgb, float gray) {
    return frameUiOrderedMask(rgb, gray, gPush.stripes);
}

float3 edgeMask(float gray, float dx) {
    return frameUiEdgeMask(gray, dx, gPush.stripes);
}

[shader("pixel")]
UiPixel psUiQuad(UiVertOut pin) {
    StructuredBuffer<UiQuad> quads = ResourceDescriptorHeap[gPush.quadsSrv];
    UiQuad q = quads[pin.quadIdx];
    if (any(pin.pxPos<q.clipRectPx.xy) || any(pin.pxPos>=q.clipRectPx.zw)) discard;
    uint kind = q.kindAndTex & 255u;
    float4 fill = unpackRgba8(q.colorRgba8);
    if (kind==1u) {
        Texture2D<float4> atlas=ResourceDescriptorHeap[NonUniformResourceIndex(q.kindAndTex>>8u)];
        float4 cov = atlas.SampleLevel(gSampPointClamp,pin.uv,0);
        return uiPixel(fill.rgb,fill.a*orderedMask(cov.rgb,cov.a),fill.a*cov.a);
    }
    if (kind==2u || kind==3u) {
        float2 p = pin.pxPos;
        float2 third = float2(asfloat(q.pad0),asfloat(q.pad1));
        float dist = kind==2u ? sdSegment(p,q.uvRect.xy,q.uvRect.zw)-max(q.borderWidthPx*.5f,.5f) :
                                sdTriangle(p,q.uvRect.xy,q.uvRect.zw,third);
        float cov = saturate(.5f-dist);
        return uiPixel(fill.rgb,fill.a*edgeMask(cov,ddx_fine(dist)),fill.a*cov);
    }
    if (kind==5u) {
        Texture2D<float4> tex=ResourceDescriptorHeap[NonUniformResourceIndex(q.kindAndTex>>8u)];
        int2 pixel=int2(pin.uv*1024.0f);
        float4 ts=tex.Load(int3(pixel,0));
        float3 mask=tex.Load(int3(pixel+int2(1024,0),0)).rgb;
        return uiPixel(ts.rgb*fill.rgb,fill.a*orderedMask(mask,ts.a),ts.a*fill.a);
    }
    if (kind==7u) {
        bool darkBg = ((q.kindAndTex & 0x100u) != 0u);
        bool hasAlbedo = (q.pad2 != kInvalidVisId);
        float3 albedoRgb = float3(1.0f, 1.0f, 1.0f);
        if (hasAlbedo) {
            Texture2D<float4> albedoTex = ResourceDescriptorHeap[q.pad2];
            albedoRgb = albedoTex.Sample(gSampLinearClamp, pin.uv).rgb;
        }
        float4 sp = frameUiMaterialSphere(pin.uv, q.rectPx.zw - q.rectPx.xy, q.uvRect,
                                          q.pad0, asfloat(q.pad1), darkBg, hasAlbedo, albedoRgb);
        return uiPixel(sp.rgb, edgeMask(sp.a, -ddx_fine(sp.a)), sp.a);
    }

    float2 center=(q.rectPx.xy+q.rectPx.zw)*.5f;
    float2 halfSize=(q.rectPx.zw-q.rectPx.xy)*.5f;
    float radius=min(q.radiusPx,min(halfSize.x,halfSize.y));
    if(kind==0u && (q.kindAndTex&0x100u)!=0u && pin.pxPos.y>=center.y) radius=0;
    FrameUiBoxSdf sdf=frameUiRoundedBoxSdf(pin.pxPos-center,halfSize,radius);
    float outer=saturate(.5f-sdf.dist);
    if(outer==0) discard;
    float4 col=fill;
    if(kind==4u) {
        Texture2D<float4> tex=ResourceDescriptorHeap[NonUniformResourceIndex(q.kindAndTex>>8u)];
        col=tex.Sample(gSampLinearClamp,pin.uv)*fill;
    } else if(kind==6u) {
        col=frameUiHslGrad(pin.uv.x,q.uvRect.x,q.uvRect.y,q.uvRect.z,int(q.uvRect.w+.5f),fill.a);
    } else if(kind==8u) {
        col=frameUiChecker(pin.pxPos-q.rectPx.xy,q.borderWidthPx,fill,unpackRgba8(q.borderRgba8));
    }
    float4 border=unpackRgba8(q.borderRgba8);
    float width=kind==8u?0:q.borderWidthPx;
    FrameUiPaint paint=frameUiRoundedBoxComposite(sdf,width,col,border,gPush.stripes);
    if(kind==0u && q.pad0!=0u) {
        float3 outside=frameUiEdgeMask(outer,sdf.dx,gPush.stripes);
        float4 line=unpackRgba8(q.pad0);
        float t=saturate(max(1.f,asfloat(q.pad1))-(pin.pxPos.y-q.rectPx.y)+.5f)*line.a;
        paint.source=float4(lerp(paint.source.rgb,line.rgb*outside,t),lerp(paint.source.a,outer,t));
        paint.coverage=float4(lerp(paint.coverage.rgb,outside,t),paint.source.a);
    }
    UiPixel result;
    result.source=paint.source;
    result.coverage=paint.coverage;
    return result;
}
