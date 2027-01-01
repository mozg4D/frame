#include "shared/frame_pbr.slang"
#include "shared/frame_sampling.h"
#include "shared/frame_patch_math.slang"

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

struct SyncPatchIn {
    float4 p0; float4 p1; float4 p2; float4 p3;
    float4 q0; float4 q1; float4 q2; float4 q3;
    float4 r0; float4 r1; float4 r2; float4 r3;
    float4 d0; float4 d1; float4 d2; float4 d3;
    float4 uv;
};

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

// 2. PathTracer TRACE_WGSL: equirect + Fresnel + GGX + multi-scatter + Smart Glass + Smart SSS
[shader("compute")]
[numthreads(1, 1, 1)]
void csSyncPtBrdf(uint3 dtid : SV_DispatchThreadID,
                  StructuredBuffer<SyncBuf4> inBuf,
                  RWStructuredBuffer<float4> outBuf) {
    SyncBuf4 s = inBuf[dtid.x];
    float2 eq = frameDirToEquirect(s.a.xyz);
    float3 dr = frameEquirectToDir(eq);
    float3 fs = fresnelSchlick(s.a.w, s.b.xyz);
    float  fd = fresnelDielectric(s.a.w, s.b.w, s.c.w);
    float  gd = ggxD(s.a.w, s.b.w);
    float  g1 = ggxG1(s.a.w, s.b.w);
    float  g2 = ggxG2(s.a.w, s.c.x, s.b.w);
    float3 ms = ggxMultiScatterScale(s.b.xyz, s.c.y, s.a.w);
    float  gf = evalSmartGlassFresnel(s.a.w, s.c.z, s.d.x > 0.0f, s.d.y > 0.0f);
    SmartSssResult sss = evalSmartSssSlab(s.b.xyz, s.c.y, s.c.x, s.d.z, s.d.w, s.d.x > 0.0f);
    outBuf[dtid.x] = float4(dr + fs + ms + sss.thinTint, fd + gd + g1 + g2 + gf + sss.thinWeight);
}

// 3. PathTracer DISPLAY_WGSL: AgX filmic tonemapping + linearToSRGB
[shader("compute")]
[numthreads(1, 1, 1)]
void csSyncPtTonemap(uint3 dtid : SV_DispatchThreadID,
                     StructuredBuffer<SyncBuf4> inBuf,
                     RWStructuredBuffer<float4> outBuf) {
    SyncBuf4 s = inBuf[dtid.x];
    float3 tm = agxToneMap(s.a.xyz);
    float3 sr = frameLinearToSRGB(tm);
    outBuf[dtid.x] = float4(sr, 1.0f);
}

// 4. Viewport material shader: triplanar projection + channel select
[shader("compute")]
[numthreads(1, 1, 1)]
void csSyncVpMaterial(uint3 dtid : SV_DispatchThreadID,
                      StructuredBuffer<SyncBuf4> inBuf,
                      RWStructuredBuffer<float4> outBuf) {
    SyncBuf4 s = inBuf[dtid.x];
    float3 cw = frameCubeWeights(s.b.xyz);
    float2 uv = frameCubeAxisUV(s.a.xyz, s.b.xyz, uint(s.a.w));
    float  mc = frameMapChannel(s.d, uint(s.b.w));
    outBuf[dtid.x] = float4(cw, mc + uv.x + uv.y);
}

// 5. Viewport surface lighting and wire contrast
[shader("compute")]
[numthreads(1, 1, 1)]
void csSyncVpWire(uint3 dtid : SV_DispatchThreadID,
                  StructuredBuffer<SyncBuf4> inBuf,
                  RWStructuredBuffer<float4> outBuf) {
    SyncBuf4 s = inBuf[dtid.x];
    float3 c = frameModulateWireStroke(s.a.xyz, s.b.xyz, s.a.w, s.b.w > 0.5f, s.c.x);
    outBuf[dtid.x] = float4(c, frameVisibleNormal(s.c.xyz, s.d.xyz).x);
}

// 6. FastPatch COMMON: safe unit/norm, quintic s5, cubic Bezier eval/deriv/tangent, Hermite, idealSpeed
[shader("compute")]
[numthreads(1, 1, 1)]
void csSyncPatchCommon(uint3 dtid : SV_DispatchThreadID,
                       StructuredBuffer<SyncPatchIn> inBuf,
                       RWStructuredBuffer<float4> outBuf) {
    SyncPatchIn s = inBuf[dtid.x];
    float3 su = fpSafeUnit(s.p0.xyz);
    float3 sn = fpSafeNorm(s.p1.xyz);
    float  q5 = fpS5(s.uv.x);
    float3 be = fpBezEval(s.p0.xyz, s.p1.xyz, s.p2.xyz, s.p3.xyz, q5);
    float3 bd = fpBezDeriv(s.p0.xyz, s.p1.xyz, s.p2.xyz, s.p3.xyz, s.uv.y);
    float3 bt = fpBezTangent(s.p0.xyz, s.p1.xyz, s.p2.xyz, s.p3.xyz, s.uv.z);
    float  sp = fpIdealSpeed(s.p3.xyz - s.p0.xyz, bt);
    float3 he = fpHermiteEval(s.p0.xyz, s.p3.xyz, bt * sp, bd, s.uv.w);
    outBuf[dtid.x] = float4(su + sn + be + he, q5 + sp);
}

// 7. FastPatch ORGANIC: density table inversion, Gregory cross-derivatives, Lagrange5, quad & tri evaluators
[shader("compute")]
[numthreads(1, 1, 1)]
void csSyncPatchOrganic(uint3 dtid : SV_DispatchThreadID,
                        StructuredBuffer<SyncPatchIn> inBuf,
                        RWStructuredBuffer<float4> outBuf) {
    SyncPatchIn s = inBuf[dtid.x];
    FpCubic c0 = fpOrgShiftEdge({ s.p0.xyz, s.p1.xyz, s.p2.xyz, s.p3.xyz }, s.p0.xyz);
    FpCubic c1 = fpOrgShiftEdge({ s.p3.xyz, s.q0.xyz, s.q1.xyz, s.q2.xyz }, s.p0.xyz);
    FpCubic c2 = fpOrgShiftEdge({ s.q2.xyz, s.q3.xyz, s.r0.xyz, s.r1.xyz }, s.p0.xyz);
    FpCubic c3 = fpOrgShiftEdge({ s.r1.xyz, s.r2.xyz, s.r3.xyz, s.p0.xyz }, s.p0.xyz);
    float dt = fpSampleOrgDensity(s.d0, s.d1, s.d2, s.d3, s.uv.x, s.uv.z > 0.5f);
    FpOrgQuadCore qc = fpEvalOrgQuadCore(c0, c1, c2, c3, dt, s.uv.y);
    FpCubic tc2 = { s.q2.xyz, s.q3.xyz, s.r0.xyz, s.p0.xyz };
    FpOrgEdgeCD cd0 = fpOrgEdgeCD(tc2, c0, c1);
    FpOrgEdgeCD cd1 = fpOrgEdgeCD(c0, c1, tc2);
    FpOrgEdgeCD cd2 = fpOrgEdgeCD(c1, tc2, c0);
    float3 tp = fpEvalOrgTriPosRaw(c0, c1, tc2, cd0, cd1, cd2, s.uv.x, s.uv.y);
    float3 lg = fpLagrange5(s.p0.xyz, s.p1.xyz, s.p2.xyz, s.p3.xyz, s.q0.xyz, s.uv.w);
    outBuf[dtid.x] = float4(qc.pos + qc.du + qc.dv + tp + lg, dt);
}
