#include "shared/frame_pbr.slang"
#include "shared/frame_curvature.slang"

// Shared WGSL/DXIL export entry points (SYNC-003).
// Compiled via Slang to BOTH SM 6.6 DXIL and WebGPU WGSL so web & native share verified math kernels.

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

    SharedPbrOutput res;
    res.directAgx = float4(agxToneMap(direct), fGlass);
    res.sssGlass  = float4(sss.thinTint, sss.thinWeight);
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
