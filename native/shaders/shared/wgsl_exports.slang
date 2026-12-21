#include "shared/frame_pbr.slang"
#include "shared/frame_curvature.slang"
#include "shared/frame_viewport_math.slang"
#include "shared/frame_patch_math.slang"

// Shared WGSL/DXIL export entry points (SYNC-003 + Phase 4).
// Compiled via Slang to BOTH SM 6.6 DXIL and WebGPU WGSL so web & native share verified math kernels
// and hardware DX12 vs hardware WebGPU execution parity can be asserted directly.

struct SharedPbrInput {
    float4 baseRough;     // rgb = base albedo, w = roughness
    float4 metalIorTrSss; // x = metallic, y = ior, z = transmission, w = sss
    float4 normalFlags;   // xyz = N, w = flags (bit0 = isClosed)
    float4 viewDir;       // xyz = V, w = wallDistMm
    float4 lightDir;      // xyz = L, w = sssRadiusMm
};

struct SharedPbrOutput {
    float4 directAgx;     // rgb = agxToneMap(direct), w = fresnelGlass
    float4 sssGlass;      // rgb = sssThinTint, w = sssThinWeight
    float4 domeVndf;      // rgb = frameEvalStudioDome(L, true), w = dot(N, sampleGgxVndf)
    float4 srgbRoundtrip; // rgb = frameLinearToSRGB(frameSrgbToLinear(base)), w = cosHemiPdf
};

[shader("compute")]
[numthreads(64, 1, 1)]
void csSharedPbrEval(uint3 dtid : SV_DispatchThreadID,
                     StructuredBuffer<SharedPbrInput> inBuf,
                     RWStructuredBuffer<SharedPbrOutput> outBuf) {
    uint i = dtid.x;
    SharedPbrInput inp = inBuf[i];
    FrameMaterialParams m;
    m.base         = inp.baseRough.rgb;
    m.rough        = inp.baseRough.w;
    m.metal        = inp.metalIorTrSss.x;
    m.ior          = inp.metalIorTrSss.y;
    m.transmission = inp.metalIorTrSss.z;
    m.sss          = inp.metalIorTrSss.w;
    m.isClosed     = (inp.normalFlags.w > 0.5f);

    float3 N = normalize(inp.normalFlags.xyz);
    float3 V = normalize(inp.viewDir.xyz);
    float3 L = normalize(inp.lightDir.xyz);

    float3 direct = evalBrdfDirect(m, N, V, L);
    float  fGlass = evalSmartGlassFresnel(max(0.0f, dot(N, V)), m.ior, true, m.isClosed);
    SmartSssResult sss = evalSmartSssSlab(m.base, m.sss, m.metal, inp.viewDir.w, inp.lightDir.w, !m.isClosed);
    float  alpha = max(0.0004f, clamp(m.rough, 0.02f, 1.0f) * clamp(m.rough, 0.02f, 1.0f));
    float3 Hvndf = frameSampleGgxVndf(N, V, alpha, 0.37f, 0.61f);
    float  cosPdf = 0.0f;
    float3 cosDir = frameSampleCosineHemisphere(N, 0.25f, 0.75f, cosPdf);
    float3 dome   = frameEvalStudioDome(L, true);
    float3 rtSrgb = frameLinearToSRGB(frameSrgbToLinear(m.base));

    SharedPbrOutput res;
    res.directAgx     = float4(agxToneMap(direct), fGlass);
    res.sssGlass      = float4(sss.thinTint, sss.thinWeight);
    res.domeVndf      = float4(dome, dot(N, Hvndf) + 0.001f * dot(N, cosDir));
    res.srgbRoundtrip = float4(rtSrgb, cosPdf);
    outBuf[i] = res;
}

struct SharedCurvInput {
    float4 p0;
    float4 p1;
    float4 p2;
    float4 n0;
    float4 n1;
    float4 n2;
    float4 a0;
    float4 a1;
    float4 a2;
};

struct SharedCurvOutput {
    float4 metrics; // x = k1, y = k2, z = maxPrincipalWorld, w = gaussianRootWorld
    float4 heat;    // rgb = curvHeatmap, w = valid
};

[shader("compute")]
[numthreads(64, 1, 1)]
void csSharedCurvatureEval(uint3 dtid : SV_DispatchThreadID,
                           StructuredBuffer<SharedCurvInput> inBuf,
                           RWStructuredBuffer<SharedCurvOutput> outBuf) {
    uint i = dtid.x;
    SharedCurvInput inp = inBuf[i];
    CurvTriII tri = curvTriII(inp.p0.xyz, inp.p1.xyz, inp.p2.xyz,
                              normalize(inp.n0.xyz), normalize(inp.n1.xyz), normalize(inp.n2.xyz),
                              1e-12f, 0.0f);
    SharedCurvOutput res;
    if (tri.valid != 0u) {
        float3 eig = curvEigen2(tri.e, tri.f, tri.g);
        float3 c0 = cross(inp.a1.xyz, inp.a2.xyz);
        float3 c1 = cross(inp.a2.xyz, inp.a0.xyz);
        float3 c2 = cross(inp.a0.xyz, inp.a1.xyz);
        float det = dot(inp.a0.xyz, c0);
        float invDet = abs(det) > 1e-20f ? (1.0f / det) : 1.0f;
        float2 wm = curvTransformMetrics(eig.x, eig.y, eig.z, tri.nT,
                                         inp.a0.xyz, inp.a1.xyz, inp.a2.xyz,
                                         c0 * invDet, c1 * invDet, c2 * invDet);
        res.metrics = float4(eig.x, eig.y, wm.x, wm.y);
        res.heat    = float4(curvHeatmap(saturate(wm.x * 0.5f)), 1.0f);
    } else {
        res.metrics = float4(0.0f, 0.0f, 0.0f, 0.0f);
        res.heat    = float4(curvHeatmap(0.0f), 0.0f);
    }
    outBuf[i] = res;
}

struct SharedViewportInput {
    float4 localPosAxis;  // xyz = localP, w = axis (0..2)
    float4 localNormSeed; // xyz = localN, w = entitySeed
    float4 baseColPx;     // rgb = baseSrgb / unlitAlbedo, w = pxX
    float4 wireDistPx;    // xyz = distPx, w = pxY
    float4 wireSpanGrid;  // xyz = span, w = pxWorld
    float4 gridCoordKind; // xy = coord2, z = pxWorldCss, w = viewKind
    float4 tangentNormal; // xyz = q (tangent-space normal), w = strength
};

struct SharedViewportOutput {
    float4 triplanarUvW;  // rgb = cubeWeights, w = cubeAxisUV.x + cubeAxisUV.y
    float4 wireStrokeIgn; // rgb = applyPlainWireStroke + dither, w = frameIgn
    float4 lineTintStep;  // rgb = frameUnshadedLineTint, w = orthoMajorStep
    float4 gridPerturbN;  // rgb = frameOrthoGridBlend, w = dot(perturbedN, N)
};

[shader("compute")]
[numthreads(64, 1, 1)]
void csSharedViewportEval(uint3 dtid : SV_DispatchThreadID,
                          StructuredBuffer<SharedViewportInput> inBuf,
                          RWStructuredBuffer<SharedViewportOutput> outBuf) {
    uint i = dtid.x;
    SharedViewportInput inp = inBuf[i];
    float3 localP = inp.localPosAxis.xyz;
    uint   axis   = uint(max(inp.localPosAxis.w, 0.0f));
    float3 localN = normalize(inp.localNormSeed.xyz);
    uint   seed   = uint(max(inp.localNormSeed.w, 0.0f));
    float3 base   = inp.baseColPx.rgb;
    uint2  px     = uint2(uint(max(inp.baseColPx.w, 0.0f)), uint(max(inp.wireDistPx.w, 0.0f)));

    float3 cw  = frameCubeWeights(localN);
    float2 cuv = frameCubeAxisUV(localP, localN, axis);
    float2 cdx = frameCubeAxisUVDeriv(float3(0.01f, 0.0f, 0.0f), localN, axis);
    float2 cdy = frameCubeAxisUVDeriv(float3(0.0f, 0.01f, 0.0f), localN, axis);
    float3 pN  = framePerturbWorldNormal(localN, float3(0.01f, 0.0f, 0.0f), float3(0.0f, 0.01f, 0.0f),
                                         cdx, cdy, inp.tangentNormal.xyz, inp.tangentNormal.w);

    float3 wireCol = frameApplyPlainWireStroke(base, base, inp.wireDistPx.xyz, inp.wireSpanGrid.xyz);
    float3 dither  = frameApplyDisplayDither8(wireCol, px);
    float  ign     = frameIgn(px, i);
    float3 tint    = frameUnshadedLineTint(base, seed);
    float  gStep   = frameOrthoGridMajorStep(inp.gridCoordKind.z);
    float3 gridCol = frameOrthoGridBlend(float3(kFrameViewportBgSrgb, kFrameViewportBgSrgb, kFrameViewportBgSrgb),
                                         inp.gridCoordKind.xy, inp.wireSpanGrid.w, inp.gridCoordKind.z,
                                         uint(max(inp.gridCoordKind.w, 0.0f)));

    SharedViewportOutput res;
    res.triplanarUvW  = float4(cw, cuv.x + cuv.y);
    res.wireStrokeIgn = float4(dither, ign);
    res.lineTintStep  = float4(tint, gStep);
    res.gridPerturbN  = float4(gridCol, dot(pN, localN));
    outBuf[i] = res;
}

struct SharedPatchInput {
    float4 c0p0;
    float4 c0p1;
    float4 c0p2;
    float4 c1p0;
    float4 c1p1;
    float4 c1p2;
    float4 c2p0;
    float4 c2p1;
    float4 c2p2;
    float4 c3p0;
    float4 c3p1;
    float4 c3p2;
    float4 density0;
    float4 density1;
    float4 density2;
    float4 density3;
    float4 uvFlags; // x = u, y = v, z = reversed (0/1), w = slerpT
};

struct SharedPatchOutput {
    float4 quadPosShift; // xyz = orgQuadCore.pos, w = orgSurfaceShift
    float4 quadNormDens; // xyz = fpSafeNorm(cross(du, dv)), w = fpSampleOrgDensity
    float4 triPosSlerp;  // xyz = fpEvalOrgTriPosRaw, w = fpAngularBlend
    float4 hermLag;      // xyz = fpHermiteEval, w = fpLagrange5.y
};

[shader("compute")]
[numthreads(64, 1, 1)]
void csSharedPatchEval(uint3 dtid : SV_DispatchThreadID,
                       StructuredBuffer<SharedPatchInput> inBuf,
                       RWStructuredBuffer<SharedPatchOutput> outBuf) {
    uint i = dtid.x;
    SharedPatchInput inp = inBuf[i];
    FpCubic c0 = { inp.c0p0.xyz, inp.c0p1.xyz, inp.c0p2.xyz, inp.c1p0.xyz };
    FpCubic c1 = { inp.c1p0.xyz, inp.c1p1.xyz, inp.c1p2.xyz, inp.c2p0.xyz };
    FpCubic c2 = { inp.c2p0.xyz, inp.c2p1.xyz, inp.c2p2.xyz, inp.c3p0.xyz };
    FpCubic c3 = { inp.c3p0.xyz, inp.c3p1.xyz, inp.c3p2.xyz, inp.c0p0.xyz };

    float u = inp.uvFlags.x;
    float v = inp.uvFlags.y;
    bool rev = inp.uvFlags.z > 0.5f;
    float st = inp.uvFlags.w;

    float densT = fpSampleOrgDensity(inp.density0, inp.density1, inp.density2, inp.density3, u, rev);
    float shift = fpOrgSurfaceShift(c0, c2, u);
    FpOrgQuadCore qc = fpEvalOrgQuadCore(c0, c1, c2, c3, densT, v);
    float3 qn = fpSafeNorm(cross(qc.du, qc.dv));

    // Also evaluate 3-sided Gregory patch on (c0, c1, closed c2->c0)
    FpCubic tc2 = { inp.c2p0.xyz, inp.c2p1.xyz, inp.c2p2.xyz, inp.c0p0.xyz };
    FpOrgEdgeCD tcd0 = fpOrgEdgeCD(tc2, c0, c1);
    FpOrgEdgeCD tcd1 = fpOrgEdgeCD(c0, c1, tc2);
    FpOrgEdgeCD tcd2 = fpOrgEdgeCD(c1, tc2, c0);
    float w1 = u * 0.6f;
    float w2 = v * (1.0f - w1) * 0.6f;
    float3 triP = fpEvalOrgTriPosRaw(c0, c1, tc2, tcd0, tcd1, tcd2, w1, w2);

    float3 dA = fpBezTangent(c0.p0, c0.p1, c0.p2, c0.p3, 0.25f);
    float3 dB = fpBezTangent(c2.p0, c2.p1, c2.p2, c2.p3, 0.75f);
    float  angW = fpAngularBlend(dA, dB, st);
    float3 sl   = fpSlerpDir(dA, dB, st);
    float3 herm = fpHermiteEval(c0.p0, c2.p0, sl * fpIdealSpeed(c2.p0 - c0.p0, sl), dB, u);
    float3 lag  = fpLagrange5(c0.p0, c0.p1, c0.p2, c1.p0, c2.p0, u);

    SharedPatchOutput res;
    res.quadPosShift = float4(qc.pos, shift);
    res.quadNormDens = float4(qn, densT);
    res.triPosSlerp  = float4(triP, angW);
    res.hermLag      = float4(herm, lag.y);
    outBuf[i] = res;
}
