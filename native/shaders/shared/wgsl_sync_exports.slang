#include "shared/frame_pbr.slang"
#include "shared/frame_sampling.h"
#include "shared/frame_ui_math.slang"

// Minimal Slang -> WGSL extraction roots used by tools/sync-slang-wgsl.mjs (Phase 5c).
// Each compute entry references the exact shared pure math helpers injected into a
// specific WGSL shader block of index.html so Slang emits clean, self-contained WGSL
// without pulling unrelated bindings or unused functions.

struct SyncBuf4 {
    float4 a;
    float4 b;
    float4 c;
    float4 d;
};

// 0. PathTracer SHARED_STRUCTS_WGSL: shared luminance helper
[shader("compute")]
[numthreads(1, 1, 1)]
void csSyncPtCommon(uint3 dtid : SV_DispatchThreadID,
                    StructuredBuffer<SyncBuf4> inBuf,
                    RWStructuredBuffer<float4> outBuf) {
    SyncBuf4 s = inBuf[dtid.x];
    outBuf[dtid.x] = float4(frameLuminance(s.a.xyz), 0.0f, 0.0f, 0.0f);
}

// 1. PathTracer TRACE_WGSL: triplanar projection + channel select + normal perturbation
[shader("compute")]
[numthreads(1, 1, 1)]
void csSyncPtViewport(uint3 dtid : SV_DispatchThreadID,
                      StructuredBuffer<SyncBuf4> inBuf,
                      RWStructuredBuffer<float4> outBuf) {
    SyncBuf4 s = inBuf[dtid.x];
    uint axis = uint(s.a.w);
    uint ch   = uint(s.b.w);
    float3 cw = frameCubeWeights(s.b.xyz);
    float2 uv = frameCubeAxisUV(s.a.xyz, s.b.xyz, axis);
    float2 du = frameCubeAxisUVDeriv(s.c.xyz, s.b.xyz, axis);
    float  mc = frameMapChannel(s.d, ch);
    float3 pn = framePerturbWorldNormal(s.b.xyz, s.a.xyz, s.c.xyz, uv, du, s.d.xyz, s.c.w);
    float2 r2 = frameBlueR2(dtid.xy, axis, ch);
    outBuf[dtid.x] = float4(cw + pn, mc + uv.x + du.y + r2.x);
}

// 2. PathTracer TRACE_WGSL: equirect + Fresnel + GGX + multi-scatter + ONB/VNDF/Sphere/Cone + Offset + Oct + Smart Glass + Smart SSS
[shader("compute")]
[numthreads(1, 1, 1)]
void csSyncPtBrdf(uint3 dtid : SV_DispatchThreadID,
                  StructuredBuffer<SyncBuf4> inBuf,
                  RWStructuredBuffer<float4> outBuf) {
    SyncBuf4 s = inBuf[dtid.x];
    float2 eq = frameDirToEquirect(s.a.xyz);
    float3 dr = frameEquirectToDir(eq);
    float3 f0 = frameDielectricF0(s.b.xyz, s.c.x, s.c.z);
    float3 fs = fresnelSchlick(s.a.w, f0);
    float3 sf = frameSurfaceFresnel(s.a.w, f0, s.b.xyz, s.c.x, s.c.z, s.d.z, s.d.x > 0.0f, s.d.y > 0.0f);
    float  gd = ggxD(s.a.w, s.b.w);
    float  g1 = ggxG1(s.a.w, s.b.w);
    float  g2 = ggxG2(s.a.w, s.c.x, s.b.w);
    float3 ms = ggxMultiScatterScale(s.b.xyz, s.c.y, s.a.w);
    FrameBrdfFront bf = frameEvalBrdfFront(
        s.b.xyz, s.c.y, s.c.x, s.c.z, s.d.z, s.d.x > 0.0f, s.d.y > 0.0f, s.a.w, s.a.xyz, s.b.xyz, s.c.xyz);
    float  gf = evalSmartGlassFresnel(s.a.w, s.c.z, s.d.x > 0.0f, s.d.y > 0.0f);
    float3 ga = evalSmartGlassAbsorption(s.b.xyz, s.c.w, s.d.z);
    FrameSmartGlassTransmit gt = frameEvalSmartGlassTransmit(
        s.a.xyz, s.b.xyz, s.c.xyz, s.d.xyz, s.b.xyz, s.c.y, s.c.z, s.d.x > 0.0f, s.d.y > 0.0f);
    SmartSssResult sss = evalSmartSssSlab(s.b.xyz, s.c.y, s.c.x, s.d.z, s.d.w, s.d.x > 0.0f);
    float3 sa = frameSssStepAlbedo(s.b.xyz);
    float  ff = frameSssSampleFreeFlight(s.c.x, s.d.w);
    FrameOnb onb = frameMakeOnb(s.a.xyz);
    float3 vl = frameSampleGgxVndfLocal(s.b.xyz, s.c.y, s.c.x, s.d.z);
    float3 cl = frameSampleCosineHemisphereLocal(s.c.x, s.d.z);
    float3 us = frameSampleUniformSphere(s.c.x, s.d.z);
    float3 uc = frameSampleUniformCone(s.a.xyz, s.a.w, s.c.x, s.d.z);
    float3 oc = frameUnpackOctNormal16(asuint(s.d.w));
    float3 ro = frameOffsetRay(s.a.xyz, s.b.xyz, s.c.w);
    outBuf[dtid.x] = float4(
        dr + fs + sf + bf.value + ms + ga + gt.dir + gt.tint + sss.thinTint + sa + onb.t + onb.b + onb.n + vl + cl + us + uc + oc + ro,
        gd + g1 + g2 + bf.pdfSpec + gf + sss.thinWeight + ff + (gt.isTir ? 1.0f : 0.0f) + (gt.togglesInside ? 2.0f : 0.0f)
    );
}

// 2b. PathTracer ATROUS_WGSL: 5x5 B-spline A-Trous kernel & joint edge-stopping weights
[shader("compute")]
[numthreads(1, 1, 1)]
void csSyncPtAtrous(uint3 dtid : SV_DispatchThreadID,
                    StructuredBuffer<SyncBuf4> inBuf,
                    RWStructuredBuffer<float4> outBuf) {
    SyncBuf4 s = inBuf[dtid.x];
    float k  = frameAtrousBSplineWeight(int(s.a.w), int(s.b.w));
    float ew = frameAtrousEdgeWeight(s.c.x, s.a.xyz, s.b.xyz, s.c.y, s.c.z, s.c.w, s.d.x, s.d.y, s.d.z, s.d.w);
    outBuf[dtid.x] = float4(k, ew, k * ew, 0.0f);
}

// 3. PathTracer DISPLAY_WGSL: AgX filmic tonemapping + linearToSRGB + IGN 8-bit dither
[shader("compute")]
[numthreads(1, 1, 1)]
void csSyncPtTonemap(uint3 dtid : SV_DispatchThreadID,
                     StructuredBuffer<SyncBuf4> inBuf,
                     RWStructuredBuffer<float4> outBuf) {
    SyncBuf4 s = inBuf[dtid.x];
    float3 tm = agxToneMap(s.a.xyz);
    float3 sr = frameLinearToSRGB(tm);
    float3 di = frameApplyDisplayDither8(sr, dtid.xy);
    outBuf[dtid.x] = float4(di, 1.0f);
}

// 4. Viewport material shader: triplanar projection + channel select + normal perturbation
[shader("compute")]
[numthreads(1, 1, 1)]
void csSyncVpMaterial(uint3 dtid : SV_DispatchThreadID,
                      StructuredBuffer<SyncBuf4> inBuf,
                      RWStructuredBuffer<float4> outBuf) {
    SyncBuf4 s = inBuf[dtid.x];
    float3 cw = frameCubeWeights(s.b.xyz);
    float2 uv = frameCubeAxisUV(s.a.xyz, s.b.xyz, uint(s.a.w));
    float  mc = frameMapChannel(s.d, uint(s.b.w));
    float3 pn = framePerturbWorldNormal(s.b.xyz, s.a.xyz, s.c.xyz, uv, s.d.xy, s.d.xyz, s.c.w);
    outBuf[dtid.x] = float4(cw + pn, mc + uv.x + uv.y);
}

// 4b. Viewport ENVIRONMENT_WGSL: dielectric F0 + Lazarov split-sum EnvBRDF + studio glass specular + IGN display dither
[shader("compute")]
[numthreads(1, 1, 1)]
void csSyncVpEnvShade(uint3 dtid : SV_DispatchThreadID,
                      StructuredBuffer<SyncBuf4> inBuf,
                      RWStructuredBuffer<float4> outBuf) {
    SyncBuf4 s = inBuf[dtid.x];
    float3 f0   = frameDielectricF0(s.a.xyz, s.a.w, s.b.w);
    float3 brdf = frameViewportEnvBrdf(f0, s.c.x, s.c.y);
    float3 gs   = frameStudioGlassSpecular(s.b.xyz * brdf, s.c.z);
    float  ign  = frameIgn(dtid.xy, uint(s.d.w));
    float3 dith = frameApplyDisplayDither8(gs, dtid.xy);
    outBuf[dtid.x] = float4(dith, brdf.x + ign);
}

// 4c. Viewport studio cubemap baker: horizon gradient + diffuse/specular spherical-Gaussian lobes
[shader("compute")]
[numthreads(1, 1, 1)]
void csSyncVpEnvBake(uint3 dtid : SV_DispatchThreadID,
                     StructuredBuffer<SyncBuf4> inBuf,
                     RWStructuredBuffer<float4> outBuf) {
    SyncBuf4 s = inBuf[dtid.x];
    float h  = frameStudioHorizon(s.a.y, s.b.x, s.b.y > 0.5f, s.b.z);
    float dl = frameStudioDiffuseLobe(s.a.x, s.b.z);
    float sl = frameStudioSpecularLobe(s.a.x, s.b.w, s.b.x);
    outBuf[dtid.x] = float4(h, dl, sl, 0.0f);
}

// 5. Viewport surface lighting, luminance, octahedral normal decode, and wire contrast
[shader("compute")]
[numthreads(1, 1, 1)]
void csSyncVpWire(uint3 dtid : SV_DispatchThreadID,
                  StructuredBuffer<SyncBuf4> inBuf,
                  RWStructuredBuffer<float4> outBuf) {
    SyncBuf4 s = inBuf[dtid.x];
    float3 c = frameModulateWireStroke(s.a.xyz, s.b.xyz, s.a.w, s.b.w > 0.5f, frameLuminance(s.a.xyz));
    float  ws = frameWireStrokeStrength(s.b.xyz, s.a.w);
    float3 n = frameDecodeOctNormal(s.c.xy);
    outBuf[dtid.x] = float4(c + n, frameVisibleNormal(s.c.xyz, s.d.xyz).x + ws);
}

// 5b. Viewport zero-Z-bias line-over-surface visibility certification
[shader("compute")]
[numthreads(1, 1, 1)]
void csSyncVpLineVis(uint3 dtid : SV_DispatchThreadID,
                     StructuredBuffer<SyncBuf4> inBuf,
                     RWStructuredBuffer<float4> outBuf) {
    SyncBuf4 s = inBuf[dtid.x];
    bool inc = frameLineIncidentTriangle(s.a.xyz, s.b.xyz, s.c.xyz, s.d.xyz, s.a.xyz + s.b.xyz, s.a.w > 0.5f);
    bool ep  = frameLineEndpointsOnPlane(s.d, s.a.xyz, s.b.xyz);
    int  sd  = frameLinePlaneSide(s.d, s.c.xyz, s.b.w);
    outBuf[dtid.x] = float4(inc ? 1.0f : 0.0f, ep ? 1.0f : 0.0f, float(sd), 0.0f);
}

// 5c. Shared octahedral 16-bit normal codec (pack / unpack / decode) for WebGPU mesh compute & paged shaders
[shader("compute")]
[numthreads(1, 1, 1)]
void csSyncOctNormal(uint3 dtid : SV_DispatchThreadID,
                     StructuredBuffer<SyncBuf4> inBuf,
                     RWStructuredBuffer<float4> outBuf) {
    SyncBuf4 s = inBuf[dtid.x];
    uint   pk = framePackOctNormal16(s.a.xyz);
    float3 up = frameUnpackOctNormal16(pk);
    float3 dc = frameDecodeOctNormal(s.b.xy);
    outBuf[dtid.x] = float4(up + dc, asfloat(pk));
}

// 6. UI SDF, LCD subpixel coverage & analytic control math
[shader("compute")]
[numthreads(1, 1, 1)]
void csSyncUiSdf(uint3 dtid : SV_DispatchThreadID,
                 StructuredBuffer<SyncBuf4> inBuf,
                 RWStructuredBuffer<float4> outBuf) {
    SyncBuf4 s = inBuf[dtid.x];
    uint stripes = uint(s.a.w);
    float3 om = frameUiOrderedMask(s.a.xyz, s.b.w, stripes);
    float3 em = frameUiEdgeMask(s.b.w, s.c.w, stripes);
    FrameUiPaint px = frameUiPixel(s.a.xyz, om + em, s.d.w);
    FrameUiBoxSdf sdf = frameUiRoundedBoxSdf(s.b.xy, s.b.zw, s.c.x);
    FrameUiPaint box = frameUiRoundedBoxComposite(sdf, s.c.y, s.a, s.d, stripes);
    float4 hg = frameUiHslGrad(s.a.x, s.b.x, s.b.y, s.b.z, int(s.b.w), s.a.w);
    float4 ck = frameUiChecker(s.b.xy, s.c.z, s.a, s.d);
    float4 sp = frameUiMaterialSphere(s.b.xy, s.b.zw, s.c, asuint(s.d.x), s.d.y, s.d.z > 0.5f, s.d.w > 0.5f, s.a.xyz);
    outBuf[dtid.x] = px.source + px.coverage + box.source + box.coverage + hg + ck + sp;
}
