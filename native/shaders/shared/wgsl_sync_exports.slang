#include "shared/frame_pbr.slang"
#include "shared/frame_sampling.h"
#include "shared/frame_patch_math.slang"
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

struct SyncPatchIn {
    float4 p0; float4 p1; float4 p2; float4 p3;
    float4 q0; float4 q1; float4 q2; float4 q3;
    float4 r0; float4 r1; float4 r2; float4 r3;
    float4 d0; float4 d1; float4 d2; float4 d3;
    float4 uv;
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
    float  fd = fresnelDielectric(s.a.w, s.b.w, s.c.w);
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
        fd + gd + g1 + g2 + bf.pdfSpec + gf + sss.thinWeight + ff + (gt.isTir ? 1.0f : 0.0f) + (gt.togglesInside ? 2.0f : 0.0f)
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

// 4b. Viewport ENVIRONMENT_WGSL: dielectric F0 + Lazarov split-sum EnvBRDF + studio glass specular
[shader("compute")]
[numthreads(1, 1, 1)]
void csSyncVpEnvShade(uint3 dtid : SV_DispatchThreadID,
                      StructuredBuffer<SyncBuf4> inBuf,
                      RWStructuredBuffer<float4> outBuf) {
    SyncBuf4 s = inBuf[dtid.x];
    float3 f0   = frameDielectricF0(s.a.xyz, s.a.w, s.b.w);
    float3 brdf = frameViewportEnvBrdf(f0, s.c.x, s.c.y);
    float3 gs   = frameStudioGlassSpecular(s.b.xyz * brdf, s.c.z);
    outBuf[dtid.x] = float4(gs, brdf.x);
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

// 6. UI SDF & LCD subpixel coverage math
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
    outBuf[dtid.x] = px.source + px.coverage + box.source + box.coverage;
}

// 7. FastPatch COMMON: Bezier/Hermite/RMF helpers, revolution/Coons, triangle/quad grid grading
[shader("compute")]
[numthreads(1, 1, 1)]
void csSyncPatchCommon(uint3 dtid : SV_DispatchThreadID,
                       StructuredBuffer<SyncPatchIn> inBuf,
                       RWStructuredBuffer<float4> outBuf) {
    SyncPatchIn s = inBuf[dtid.x];
    float3 su = fpSafeUnit(s.p0.xyz);
    float3 sn = fpSafeNorm(s.p1.xyz);
    float3 pv = fpPerpVec(s.p0.xyz, s.p1.xyz);
    float  q5 = fpS5(s.uv.x);
    float3 be = fpBezEval(s.p0.xyz, s.p1.xyz, s.p2.xyz, s.p3.xyz, q5);
    float3 bd = fpBezDeriv(s.p0.xyz, s.p1.xyz, s.p2.xyz, s.p3.xyz, s.uv.y);
    float3 bt = fpBezTangent(s.p0.xyz, s.p1.xyz, s.p2.xyz, s.p3.xyz, s.uv.z);
    float  sp = fpIdealSpeed(s.p3.xyz - s.p0.xyz, bt);
    float3 he = fpHermiteEval(s.p0.xyz, s.p3.xyz, bt * sp, bd, s.uv.w);
    float3 sl = fpSlerpDir(su, sn, s.uv.x, pv);
    float3 ab = fpAngularBlendDir(su, sn, s.uv.y);
    bool   ce = fpIsCanonicalEdge(s.p0.xyz, s.p3.xyz);
    FpCubic c0 = { s.p0.xyz, s.p1.xyz, s.p2.xyz, s.p3.xyz };
    FpCubic c1 = { s.q0.xyz, s.q1.xyz, s.q2.xyz, s.q3.xyz };
    FpCubic c2 = { s.r0.xyz, s.r1.xyz, s.r2.xyz, s.r3.xyz };
    FpCubic c3 = { s.d0.xyz, s.d1.xyz, s.d2.xyz, s.d3.xyz };
    float4 lw = fpLineWeights(c0);
    float3 ap = fpAimInPlane(s.p1.xyz, su, sn);
    float3 lg = fpLagrange5(s.p0.xyz, s.p1.xyz, s.p2.xyz, s.p3.xyz, s.q0.xyz, s.uv.w);
    FpRevolution rev = fpDetectRevolution(s.uv.x, uint(s.uv.y), c0, c1, c2, c3);
    float3 rs = fpEvalRevolutionSpan(s.p0.xyz, s.p3.xyz, rev.axis.xyz, rev.hdr.z, rev.hdr.w, s.uv.z);
    float3 cq = fpEvalCoonsQuad(s.p0.xyz, s.p1.xyz, s.p2.xyz, s.p3.xyz, s.q0.xyz, s.q1.xyz, s.q2.xyz, s.q3.xyz, s.uv.x, s.uv.y);
    FpTriCorner tc = fpGridTriCorner(s.d0.xyz);
    float3 sq = fpGridTriSymQ(s.d1.xyz);
    float3 sb = fpGridTriSymBlend(s.d1.xyz, sq, s.d2.xyz);
    float3 tr = fpGridTriRailRow(tc.k, s.uv.x, s.uv.y, s.uv.z, su, sn);
    uint2  sr = fpSparseQuadRails(uint(s.d3.x), uint4(uint(s.d3.x), uint(s.d3.y), uint(s.d3.z), uint(s.d3.w)));
    float2 sg = fpGradeSparseQuad(uint(s.d3.x), s.uv.xy, s.uv.zw);
    float  ek = fpEdgeKnotBlend(s.uv.x, s.uv.y, s.uv.z, uint(s.d3.y));
    float  ra = fpRmfArcFromTable(s.uv.x, s.uv.y, s.uv.z, ce, rev.ok);
    outBuf[dtid.x] = float4(su + sn + pv + be + he + sl + ab + lw.xyz + ap + lg + rs + cq + sb + tr,
                            q5 + sp + float(sr.x + sr.y + tc.left + tc.right) + tc.strength + sg.x + sg.y + ek + ra);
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
