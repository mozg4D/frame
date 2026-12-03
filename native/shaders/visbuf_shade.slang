#include "common.slang"
#include "shared/frame_curvature.slang"

// Single-pass Visibility Buffer Shading Compute Shader:
// - Unified Shared Slang PBR GGX + Multi-Scattering + Smart Glass / Smart SSS + AgX (SYNC-003)
// - Exact analytic perspective-correct barycentrics & physical-pixel wireframe derivatives
// - Live Weingarten Surface Curvature heatmap mode (shared/frame_curvature.slang)
// - Exact per-pixel Motion Vectors (DLSS-RR ready!)
// - Analytic Reverse-Z CAD World Grid & XYZ Axes

struct BaryDeriv {
    float3 lambda;
    float3 ddx;
    float3 ddy;
};

// Exact perspective-correct barycentrics + screen-space derivatives in NDC space (Schultz / Hable VisBuf derivation)
inline BaryDeriv computeBarycentrics(float4 c0, float4 c1, float4 c2, float2 pixelNdc, float2 invScreenHalf) {
    float3 invW = 1.0f / float3(c0.w, c1.w, c2.w);
    float2 ndc0 = c0.xy * invW.x;
    float2 ndc1 = c1.xy * invW.y;
    float2 ndc2 = c2.xy * invW.z;

    float invDet = rcp(determinant(float2x2(ndc2 - ndc1, ndc0 - ndc1)));
    float3 ddx_ = float3(ndc1.y - ndc2.y, ndc2.y - ndc0.y, ndc0.y - ndc1.y) * invDet * invW;
    float3 ddy_ = float3(ndc2.x - ndc1.x, ndc0.x - ndc2.x, ndc1.x - ndc0.x) * invDet * invW;

    float ddxSum = dot(ddx_, float3(1, 1, 1));
    float ddySum = dot(ddy_, float3(1, 1, 1));

    float2 deltaV = pixelNdc - ndc0;
    float interpInvW = invW.x + deltaV.x * ddxSum + deltaV.y * ddySum;
    float interpW = rcp(max(abs(interpInvW), 1e-12f)) * (interpInvW < 0.0f ? -1.0f : 1.0f);

    BaryDeriv res;
    res.lambda.x = interpW * (invW.x + deltaV.x * ddx_.x + deltaV.y * ddy_.x);
    res.lambda.y = interpW * (0.0f   + deltaV.x * ddx_.y + deltaV.y * ddy_.y);
    res.lambda.z = interpW * (0.0f   + deltaV.x * ddx_.z + deltaV.y * ddy_.z);

    // Convert derivatives from NDC units to 1-pixel steps
    float2 scale = invScreenHalf * 2.0f; // 2/W, -2/H
    res.ddx = (ddx_ * interpW - res.lambda * (ddxSum * interpW)) * scale.x;
    res.ddy = (ddy_ * interpW - res.lambda * (ddySum * interpW)) * (-scale.y);
    return res;
}

inline float3 evalStudioLighting(float3 N, float3 V, float3 albedo, float roughness, float metallic, uint matType) {
    FrameMaterialParams mat;
    mat.base         = albedo;
    mat.rough        = clamp(roughness, 0.02f, 1.0f);
    mat.metal        = saturate(metallic);
    mat.ior          = 1.5f;
    mat.transmission = (matType == 1u) ? 0.85f : 0.0f;
    mat.sss          = (matType == 2u) ? 0.85f : 0.0f;
    mat.isClosed     = true;

    float3 F0 = lerp(float3(0.04f, 0.04f, 0.04f), albedo, mat.metal);
    float3 R = reflect(-V, N);
    float NdotV = max(dot(N, V), 0.001f);

    // 3 studio directional lights (Key warm, Rim cool, Fill subtle) using shared Frame BRDF
    const float3 L0 = normalize(float3( 0.55f,  0.78f,  0.42f));
    const float3 C0 = float3(2.35f, 2.28f, 2.18f);
    const float3 L1 = normalize(float3(-0.72f,  0.35f, -0.58f));
    const float3 C1 = float3(0.82f, 0.96f, 1.25f);
    const float3 L2 = normalize(float3( 0.10f, -0.85f,  0.45f));
    const float3 C2 = float3(0.32f, 0.35f, 0.40f);

    float3 dirs[3] = {L0, L1, L2};
    float3 cols[3] = {C0, C1, C2};
    float3 total = float3(0.0f, 0.0f, 0.0f);
    [unroll]
    for (int i = 0; i < 3; ++i) {
        total += evalBrdfDirect(mat, N, V, dirs[i]) * cols[i];
    }

    // Hemisphere ambient + specular environment reflection (with Smart Glass Fresnel when transmissive)
    float hemi = N.y * 0.5f + 0.5f;
    float3 envDiff = lerp(float3(0.11f, 0.12f, 0.14f), float3(0.34f, 0.38f, 0.44f), hemi);
    float specHemi = saturate(R.y * 0.5f + 0.5f);
    float3 envSpec = lerp(float3(0.08f, 0.09f, 0.11f), float3(0.52f, 0.58f, 0.68f), pow(specHemi, 2.0f));
    float3 Fenv = F0 + (max(float3(1.0f - mat.rough, 1.0f - mat.rough, 1.0f - mat.rough), F0) - F0) * pow(1.0f - NdotV, 5.0f);
    if (mat.transmission > 0.0f) {
        float fg = evalSmartGlassFresnel(NdotV, mat.ior, true, mat.isClosed);
        float3 transTint = lerp(float3(0.20f, 0.24f, 0.29f), albedo, 0.35f) * (1.0f - fg);
        total += transTint * (1.0f - mat.metal) + float3(fg, fg, fg) * envSpec * 1.4f;
    } else {
        total += (1.0f - mat.metal) * albedo * envDiff + Fenv * envSpec * (1.0f - mat.rough * 0.65f);
    }

    return total;
}

inline float3 blendWorldGrid(float3 baseColor, float2 pixelCenter, float sceneDepthRevZ) {
    // Reconstruct camera-relative ray through pixel
    float2 uv  = pixelCenter * gFrame.viewportSize.zw;
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);

    float4 pNear = mul(gFrame.invViewProjCameraRel, float4(ndc, 1.0f, 1.0f));
    float4 pFar  = mul(gFrame.invViewProjCameraRel, float4(ndc, 0.01f, 1.0f));
    float3 rayDir = normalize(pFar.xyz / pFar.w - pNear.xyz / pNear.w);

    // Intersect plane y_world = 0 -> y_camRel = -camWorldY
    float camY = gFrame.cameraWorldPosFrac.y;
    if (abs(rayDir.y) < 1e-5f) return baseColor;
    float t = -camY / rayDir.y;
    if (t <= 0.0f) return baseColor;

    float3 hitRel = rayDir * t;
    float4 hitClip = mul(gFrame.viewProjCameraRel, float4(hitRel, 1.0f));
    float  gridRevZ = hitClip.z / hitClip.w;

    // Reverse-Z depth test against opaque geometry!
    if (gridRevZ < sceneDepthRevZ) return baseColor;

    float2 worldXZ = gFrame.cameraWorldPosFrac.xz + hitRel.xz;
    float dist = length(hitRel);
    float fade = saturate(1.0f - dist / 450.0f);
    fade *= fade;
    if (fade <= 0.001f) return baseColor;

    // Pixel footprint estimate for crisp anti-aliased lines
    float pxWorld = max(dist * gFrame.viewportSize.w * 2.0f * tan(gFrame.prevCameraOffsetGpuOrigin.w * 0.5f), 1e-4f);

    // Minor (1m) and Major (10m) adaptive grid
    float2 g1  = abs(frac(worldXZ - 0.5f) - 0.5f) / pxWorld;
    float  l1  = 1.0f - saturate(min(g1.x, g1.y));
    float2 g10 = abs(frac(worldXZ * 0.1f - 0.5f) - 0.5f) / (pxWorld * 0.1f);
    float  l10 = 1.0f - saturate(min(g10.x, g10.y));

    float3 col = baseColor;
    col = lerp(col, float3(0.24f, 0.26f, 0.29f), l1 * 0.30f * fade * saturate(1.0f - pxWorld * 2.0f));
    col = lerp(col, float3(0.34f, 0.37f, 0.42f), l10 * 0.55f * fade);

    // World X (red) and Z (blue) axes
    float axX = 1.0f - saturate(abs(worldXZ.y) / (pxWorld * 1.4f));
    float axZ = 1.0f - saturate(abs(worldXZ.x) / (pxWorld * 1.4f));
    col = lerp(col, float3(0.85f, 0.25f, 0.28f), axX * 0.85f * fade);
    col = lerp(col, float3(0.24f, 0.48f, 0.90f), axZ * 0.85f * fade);
    return col;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void csVisBufShade(uint3 dtid : SV_DispatchThreadID) {
    uint2 px = dtid.xy;
    if (px.x >= uint(gFrame.viewportSize.x) || px.y >= uint(gFrame.viewportSize.y)) return;

    Texture2D<uint2>   visBuf    = ResourceDescriptorHeap[gFrame.bindless1.w];
    Texture2D<float>   depthBuf  = ResourceDescriptorHeap[gFrame.bindless2.x];
    RWTexture2D<float4> colorOut = ResourceDescriptorHeap[gFrame.bindless2.y];
    RWTexture2D<float2> motionOut = ResourceDescriptorHeap[gFrame.bindless2.z];

    uint2 vis = visBuf.Load(int3(px, 0));
    float depthRevZ = depthBuf.Load(int3(px, 0));
    float2 pixelCenter = float2(px) + 0.5f;
    float2 uv = pixelCenter * gFrame.viewportSize.zw;

    // Studio dark-gray CAD background gradient (sRGB values matching Frame viewport)
    float3 bg = lerp(float3(0.19f, 0.205f, 0.23f), float3(0.135f, 0.145f, 0.165f), uv.y);

    if (vis.x == 0u) {
        float3 col = blendWorldGrid(bg, pixelCenter, 0.0f);
        colorOut[px]  = float4(col, 1.0f);
        motionOut[px] = float2(0.0f, 0.0f);
        return;
    }

    uint instIdx      = vis.x - 1u;
    uint localMeshlet = vis.y >> 8u;
    uint localTri     = vis.y & 0xFFu;

    StructuredBuffer<GpuInstanceData> instances    = ResourceDescriptorHeap[gFrame.bindless0.x];
    StructuredBuffer<GpuMeshDesc>     meshes       = ResourceDescriptorHeap[gFrame.bindless0.y];
    StructuredBuffer<GpuVertex>       vertices     = ResourceDescriptorHeap[gFrame.bindless0.z];
    StructuredBuffer<GpuMeshlet>      meshlets     = ResourceDescriptorHeap[gFrame.bindless0.w];
    StructuredBuffer<uint>            meshletVerts = ResourceDescriptorHeap[gFrame.bindless1.x];
    StructuredBuffer<uint>            meshletTris  = ResourceDescriptorHeap[gFrame.bindless1.y];

    GpuInstanceData inst = instances[instIdx];
    GpuMeshDesc     mesh = meshes[inst.meshIndex];
    GpuMeshlet      ml   = meshlets[mesh.meshletBase + localMeshlet];

    uint packedTri = meshletTris[mesh.meshletTriangleBase + ml.triangleOffset + localTri];
    uint i0 = meshletVerts[mesh.meshletVertexBase + ml.vertexOffset + (packedTri & 0xFFu)];
    uint i1 = meshletVerts[mesh.meshletVertexBase + ml.vertexOffset + ((packedTri >> 8u) & 0xFFu)];
    uint i2 = meshletVerts[mesh.meshletVertexBase + ml.vertexOffset + ((packedTri >> 16u) & 0xFFu)];

    GpuVertex v0 = vertices[mesh.vertexBase + i0];
    GpuVertex v1 = vertices[mesh.vertexBase + i1];
    GpuVertex v2 = vertices[mesh.vertexBase + i2];

    float3 p0Gpu = transformPointGpuOrigin(inst, v0.pos);
    float3 p1Gpu = transformPointGpuOrigin(inst, v1.pos);
    float3 p2Gpu = transformPointGpuOrigin(inst, v2.pos);

    float3 p0Rel = p0Gpu - gFrame.cameraOffsetGpuOrigin.xyz;
    float3 p1Rel = p1Gpu - gFrame.cameraOffsetGpuOrigin.xyz;
    float3 p2Rel = p2Gpu - gFrame.cameraOffsetGpuOrigin.xyz;

    float4 c0 = mul(gFrame.viewProjCameraRel, float4(p0Rel, 1.0f));
    float4 c1 = mul(gFrame.viewProjCameraRel, float4(p1Rel, 1.0f));
    float4 c2 = mul(gFrame.viewProjCameraRel, float4(p2Rel, 1.0f));

    float2 pixelNdc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    BaryDeriv bd = computeBarycentrics(c0, c1, c2, pixelNdc, gFrame.viewportSize.zw);

    float3 posGpu = p0Gpu * bd.lambda.x + p1Gpu * bd.lambda.y + p2Gpu * bd.lambda.z;
    float3 posRel = posGpu - gFrame.cameraOffsetGpuOrigin.xyz;

    // Motion vector in UV space (ready for DLSS Ray Reconstruction / Super Resolution!)
    float3 prevPosRel = posGpu - gFrame.prevCameraOffsetGpuOrigin.xyz;
    float4 prevClip = mul(gFrame.prevViewProjCameraRel, float4(prevPosRel, 1.0f));
    float2 prevNdc  = prevClip.xy / max(abs(prevClip.w), 1e-6f);
    float2 prevUv   = float2(prevNdc.x * 0.5f + 0.5f, 0.5f - prevNdc.y * 0.5f);
    float2 motionUv = prevUv - uv;

    // Interpolate world normal
    float3 n0 = unpackOctNormal(v0.octNormal);
    float3 n1 = unpackOctNormal(v1.octNormal);
    float3 n2 = unpackOctNormal(v2.octNormal);
    float3 localN = normalize(n0 * bd.lambda.x + n1 * bd.lambda.y + n2 * bd.lambda.z);
    float3 worldN = transformNormalWorld(inst, localN);
    float3 V      = normalize(-posRel);
    if (dot(worldN, V) < 0.0f) worldN = -worldN; // Two-sided CAD safety

    float4 baseCol   = unpackRgba8(inst.colorRgba8);
    float  roughness = float((inst.flagsAndMaterial >> 8u) & 0xFFu) / 255.0f;
    float  metallic  = float((inst.flagsAndMaterial >> 16u) & 0xFFu) / 255.0f;
    uint   matType   = (inst.flagsAndMaterial >> 24u) & 0xFFu;

    uint mode = gFrame.counts.z;
    float3 albedo = baseCol.rgb;
    if (mode == 2u) {
        // Meshlet visualization mode (proves 64-tri meshlets & GPU culling!)
        albedo = hashColor(instIdx * 131u + localMeshlet + 17u);
        roughness = 0.45f;
        metallic  = 0.05f;
        matType   = 0u;
    }

    float3 lit = evalStudioLighting(worldN, V, albedo, roughness, metallic, matType);
    float3 col = agxToneMap(lit);

    // Solid + Wire mode (analytic physical-pixel barycentric derivatives — zero extra geometry pass!)
    if (mode == 1u) {
        // Exact physical-pixel edge distance from analytic derivatives
        float3 grad = sqrt(bd.ddx * bd.ddx + bd.ddy * bd.ddy);
        float3 distPx = abs(bd.lambda) / max(grad, float3(1e-6f, 1e-6f, 1e-6f));
        float minEdge = min(min(distPx.x, distPx.y), distPx.z);
        // Attenuate dense micro-triangles smoothly (matching Frame's plainSurfaceWire contract!)
        float triScale = saturate(min(min(rcp(max(grad.x, 1e-5f)), rcp(max(grad.y, 1e-5f))), rcp(max(grad.z, 1e-5f))) * 0.14f);
        float wireAlpha = (1.0f - smoothstep(0.45f, 1.35f, minEdge)) * 0.55f * triScale;
        float luma = dot(col, float3(0.299f, 0.587f, 0.114f));
        float3 wireColor = luma > 0.45f ? float3(0.06f, 0.07f, 0.09f) : float3(0.86f, 0.90f, 0.95f);
        col = lerp(col, wireColor, wireAlpha);
    } else if (mode == 3u) {
        // Motion Vectors debug mode
        col = float3(abs(motionUv) * 25.0f, 0.08f);
    } else if (mode == 4u) {
        // Live Surface Curvature Bend mode (shared/frame_curvature.slang: Weingarten II + affine transform)
        CurvTriII triII = curvTriII(v0.pos, v1.pos, v2.pos, n0, n1, n2, 1e-12f, 0.0f);
        float bendWorld = 0.0f;
        if (triII.valid != 0u) {
            float3 eig = curvEigen2(triII.e, triII.f, triII.g);
            float3 a0 = float3(inst.r0.x, inst.r1.x, inst.r2.x);
            float3 a1 = float3(inst.r0.y, inst.r1.y, inst.r2.y);
            float3 a2 = float3(inst.r0.z, inst.r1.z, inst.r2.z);
            float3 c0 = cross(a1, a2);
            float3 c1 = cross(a2, a0);
            float3 c2 = cross(a0, a1);
            float det = dot(a0, c0);
            float invDet = abs(det) > 1e-20f ? (1.0f / det) : 1.0f;
            float2 wm = curvTransformMetrics(eig.x, eig.y, eig.z, triII.nT, a0, a1, a2, c0 * invDet, c1 * invDet, c2 * invDet);
            bendWorld = wm.x;
        }
        float shadeMod = 0.65f + 0.35f * saturate(dot(worldN, V));
        col = curvHeatmap(1.0f - exp(-bendWorld * 0.45f)) * shadeMod;
    }

    // Selection & Hover presentation (Frame accent cyan/amber)
    if ((inst.flagsAndMaterial & kEntitySelected) != 0u) {
        float rim = pow(1.0f - saturate(dot(worldN, V)), 2.2f);
        col = lerp(col, float3(0.22f, 0.78f, 1.0f), 0.28f + rim * 0.45f);
    } else if ((inst.flagsAndMaterial & kEntityHovered) != 0u) {
        float rim = pow(1.0f - saturate(dot(worldN, V)), 2.5f);
        col = lerp(col, float3(1.0f, 0.75f, 0.25f), 0.16f + rim * 0.30f);
    }

    // Composite world grid over geometry where grid is closer than surface
    col = blendWorldGrid(col, pixelCenter, depthRevZ);

    colorOut[px]  = float4(col, 1.0f);
    motionOut[px] = motionUv;
}
